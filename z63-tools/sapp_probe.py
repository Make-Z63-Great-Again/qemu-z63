#!/usr/bin/env python3
"""Boot a ZFlashCore SAPP payload on the nikon-z63 QEMU machine, then use
QMP to stop the VM, read the PC, and scan BUFFER_EXT for the payload's
published whiteboard. Prints the whiteboard's mount/boot_mount/identity.

The payload is the real AnyZcam/ZFlashCore SAPP-Z6III-*.bin; QEMU runs it,
not a host-side mock. `mount`/`boot_mount` are the values the payload itself
published after its nf_init + FTL mount, so this distinguishes a real
READY mount from NF_UNAVAILABLE/FAILED on an erased or mismatched image.
"""
import argparse
import filecmp
import json
import os
import re
import shutil
import socket
import tempfile
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

MOUNTS = ["UNKNOWN", "MOUNTING", "READY", "NF_UNAVAILABLE", "FAILED",
          "INVALID", "DISABLED", "ARENA_UNAVAILABLE"]
WB_INFO_OFF = 432
WB_BUILD_OFF = 568
WB_BUILD_SIZE = 112


class Qmp:
    def __init__(self, port, timeout=30):
        self.s = socket.create_connection(("127.0.0.1", port), timeout)
        self.s.settimeout(timeout)
        self.f = self.s.makefile("rwb", 0)
        self.f.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, execute, **args):
        self.f.write((json.dumps({"execute": execute, "arguments": args}) +
                      "\n").encode())
        while True:
            r = json.loads(self.f.readline())
            if "return" in r:
                return r["return"]
            if "error" in r:
                raise RuntimeError(r["error"])

    def hmp(self, line):
        r = self.cmd("human-monitor-command", **{"command-line": line})
        return r if isinstance(r, str) else json.dumps(r)


def find_whiteboards(blob, base):
    out = []
    needle = b"Z6III\x00"
    pos = 0
    while True:
        i = blob.find(needle, pos)
        if i < 0:
            break
        pos = i + 1
        build = i - 92
        wb = build - WB_BUILD_OFF
        if wb < 0 or wb + WB_BUILD_OFF + WB_BUILD_SIZE > len(blob):
            continue
        b = blob[wb + WB_BUILD_OFF:wb + WB_BUILD_OFF + WB_BUILD_SIZE]
        info = blob[wb + WB_INFO_OFF:wb + WB_INFO_OFF + 32]
        if b[0] != 1 or b[2] not in (1, 2) or info[0] != 1:
            continue
        rec = {
            "wb_addr": hex(base + wb),
            "build_addr": hex(base + wb + WB_BUILD_OFF),
            "schema": b[0], "flags": b[1], "profile": b[2],
            "utc_iso": b[68:92].split(b"\x00", 1)[0].decode("ascii", "replace"),
            "model": b[92:108].split(b"\x00", 1)[0].decode("ascii", "replace"),
            "info_version": info[0], "known": hex(info[1]),
            "card": info[3], "nf": info[4], "nf_reason": info[5],
            "boot_mount": info[6], "boot_mount_name":
                MOUNTS[info[6]] if info[6] < len(MOUNTS) else str(info[6]),
            "boot_reason": info[7],
            "mount": info[30], "mount_name":
                MOUNTS[info[30]] if info[30] < len(MOUNTS) else str(info[30]),
            "mount_reason": info[31],
            "fw": info[8:21].split(b"\x00", 1)[0].decode("ascii", "replace"),
            "serial": info[21:30].split(b"\x00", 1)[0].decode("ascii", "replace"),
        }
        out.append(rec)
    return out


def sap_reply(usb, ep, request_id, nonce):
    pending = bytearray()
    for _ in range(256):
        if len(pending) < 16:
            pending.extend(usb.bulk_in(ep, 512))
            continue
        magic, kind, code, rid, size, crc, hcrc = struct.unpack_from("<2sBBHHII", pending)
        if (magic != bytes([1, 241]) or rid != request_id or not 12 <= size <= 1036
                or hcrc != zlib.crc32(pending[:12])):
            raise ValueError("invalid SAP1 header")
        if len(pending) < 16 + size:
            pending.extend(usb.bulk_in(ep, 512))
            continue
        payload = pending[16:16+size]
        del pending[:16+size]
        if crc != zlib.crc32(payload) or payload[4:12] != nonce:
            raise ValueError("invalid SAP1 payload")
        if kind == 0x80:
            return code, bytes(payload)
        if kind != 0x81:
            raise ValueError("unexpected SAP1 response")
    raise TimeoutError("no SAP1 completion")


def verify_plugin(port, name, data, check, action, test_write):
    from ptp import UsbIp
    usb = UsbIp(f"127.0.0.1:{port}")
    nonce = os.urandom(8)
    try:
        if (usb.vid, usb.pid) != (0x1209, 1):
            raise ValueError("unexpected virtual SAPP device")
        cfg = usb.control(0x80, 6, 0x200, 0, 75)
        i, bulk = 0, {}
        while i < len(cfg):
            if cfg[i] < 2 or i + cfg[i] > len(cfg):
                raise ValueError("invalid USB descriptor")
            if cfg[i+1] == 5 and cfg[i] >= 7 and cfg[i+3] & 3 == 2:
                bulk[cfg[i+2] >> 7] = cfg[i+2] & 15
            i += cfg[i]
        usb.control(0, 9, cfg[5], 0, b'')
        usb.control(0x21, 0x20, 0, 0, struct.pack('<IBBB', 115200, 0, 0, 8))
        usb.control(0x21, 0x22, 3, 0, b'')
        time.sleep(0.25)

        def send(op, rid, body):
            h = struct.pack('<BBBBHHI', 1, 241, 1, op, rid, len(body), zlib.crc32(body))
            usb.bulk_out(bulk[0], h + struct.pack('<I', zlib.crc32(h)) + body)
            code, reply = sap_reply(usb, bulk[1], rid, nonce)
            if code or len(reply) < 24 or reply[12] != op or (rid and reply[:12] != body[:12]):
                detail = int.from_bytes(reply[16:20], "little", signed=True)
                raise ValueError(f"SAP1 op={op:#x} code={code} detail={detail} invalid or failed completion")
            return reply

        epoch = send(1, 0, struct.pack('<BBH', 1, 1, 0) + nonce)[:12]
        operand = epoch + name.encode('ascii')
        reply = send(0x26, 1, operand)
        if not data or reply[24:] != struct.pack('<II', len(data), zlib.crc32(data)):
            raise ValueError("SAPP file size or CRC mismatch")
        print(f"SAPP CARD_HASH bytes={len(data)} match=True", flush=True)
        if test_write:
            send(0x29, 2, epoch + b"PROBE.BIN")
        if check:
            send(0x14, 2, operand)
            print("SAPP PATCH_CHECK pass=True")
        if action:
            send(0x15 if action == "install" else 0x16, 3, operand if action == "install" else epoch)
            print(f"SAPP virtual {action} completion=True")
            send(0x18, 4, epoch)
            print("SAPP HISTORY completion=True")
    finally:
        usb.s.close()


def ensure_identity(wbs):
    if len(wbs) != 1 or wbs[0].get("fw") != "Ver.02.01.i0":
        raise ValueError("SAPP host gate rejected firmware identity")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default=os.environ.get("FENESTRA_QEMU"))
    ap.add_argument("--sapp", required=True, help="local ZFlashCore SAPP-Z6III-*.bin (not in the repo)")
    ap.add_argument("--nand", required=True)
    ap.add_argument("--card", type=Path, help="copy a private virtual card into the run directory")
    ap.add_argument("--bios", help="private local EG image for firmware identity")
    ap.add_argument("--snor")
    ap.add_argument("--verify-plugin", help="compare SAPP CARD_HASH to a root exFAT plugin")
    ap.add_argument("--original", type=Path, help="private EG reference for exact rollback validation")
    ap.add_argument("--virtual-action", choices=("install", "revert"))
    ap.add_argument("--test-card-write", action="store_true", help="rename an inert marker in a private card copy")
    ap.add_argument("--check-plugin", action="store_true", help="also request read-only PATCH_CHECK")
    ap.add_argument("--lock-timeout", type=float, default=0)
    ap.add_argument("--run-dir", required=True)
    ap.add_argument("--port", type=int, default=4521)
    ap.add_argument("--seconds", type=float, default=8.0)
    ap.add_argument("--snap-every", type=float, default=0,
                    help="stop/read PC/cont every N seconds while waiting")
    ap.add_argument("--smp", type=int, default=1)
    ap.add_argument("--icount-shift", type=int, default=None,
                    help="use -icount shift=N,sleep=off (payload waits on CNTPCT)")
    ap.add_argument("--machine-extra", default="")
    a = ap.parse_args()
    if not a.qemu or not os.environ.get("FENESTRA_QEMU_LOCK"):
        ap.error("set FENESTRA_QEMU and FENESTRA_QEMU_LOCK")
    if a.test_card_write and (not a.verify_plugin or a.check_plugin or a.virtual_action):
        ap.error("test-card-write requires a separate verify-plugin run")
    if a.original and a.virtual_action != "revert":
        ap.error("--original is only for revert")
    if a.virtual_action == "revert" and not a.original:
        ap.error("revert requires --original")
    if a.virtual_action:
        if not a.verify_plugin or not a.bios or a.machine_extra:
            ap.error("virtual action requires verify-plugin and bios without machine overrides")
        a.check_plugin = a.virtual_action == "install"
    if a.check_plugin and not a.verify_plugin:
        ap.error("check-plugin requires verify-plugin")
    if a.verify_plugin and (not a.card or not re.fullmatch(r"[A-Za-z0-9_-]{1,64}[.]zplugin", a.verify_plugin)):
        ap.error("verify-plugin requires a virtual card and simple root .zplugin name")
    if a.machine_extra and not all(re.fullmatch(r"[a-z0-9-]+=[a-zA-Z0-9_:-]+", pair)
                                   and pair.split("=", 1)[0] not in ("sapp", "nand", "snor-user", "usbip")
                                   for pair in a.machine_extra.split(",")):
        ap.error("machine-extra may not override media or supply paths")
    for value in (a.sapp, a.run_dir, a.bios, a.original, a.nand, a.snor, a.card, os.environ["FENESTRA_QEMU_LOCK"]):
        if value and any(str(p).lower().startswith(("e:", "\\\\", "/dev/")) or "," in str(p)
                         for p in (value, Path(value).absolute())):
            ap.error("expected a local path")
        if value and (str(Path(value).resolve()).lower().startswith(("e:", "\\\\", "/dev/"))
                      or "," in str(Path(value).resolve())):
            ap.error("expected a local path")
    run = Path(a.run_dir).resolve()
    run.mkdir(parents=True, exist_ok=True)
    lock = Path(os.environ["FENESTRA_QEMU_LOCK"])
    token = f"sapp-probe {os.getpid()} {time.time_ns()}"
    deadline = time.monotonic() + a.lock_timeout
    while True:
        try:
            with lock.open("x") as stream:
                stream.write(token)
            break
        except FileExistsError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.3)
    try:
        return probe(a, run)
    finally:
        if lock.exists() and lock.read_text() == token:
            lock.unlink()


def probe(a, run):
    private = Path(tempfile.mkdtemp(prefix="media-", dir=run))

    def copy(src, name):
        if not Path(src).is_file():
            raise ValueError("private regular file required")
        return Path(shutil.copyfile(src, private / name)).as_posix()

    mach = "nikon-z63,sapp=%s,nand=%s,mcu-peer=off,body-resume=off,power-off=continue" % (
        Path(a.sapp).resolve().as_posix(), copy(a.nand, "nand.img"))
    if a.snor:
        mach += ",snor-user=" + copy(a.snor, "snor.bin")
    if a.verify_plugin:
        from fenestra_flow import exfat_files
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        mach += f",usbip=tcp:127.0.0.1:{port}"
    if a.machine_extra:
        mach += "," + a.machine_extra
    cmd = [a.qemu, "-name", "z63sapp", "-machine", mach,
           "-cpu", "cortex-a53", "-smp", str(a.smp),
           "-display", "none", "-monitor", "none", "-serial", "null",
           "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % a.port,
           "-action", "shutdown=pause"]
    if a.bios:
        cmd += ["-bios", copy(a.bios, "private.rom")]
    if a.card:
        cmd += ["-drive", "if=none,id=sappcard,format=raw,file=" + copy(a.card, "card.raw")]
    if a.verify_plugin:
        files = exfat_files(private / "card.raw")
        data = files[a.verify_plugin]
        if a.test_card_write and files != {a.verify_plugin: data, "PROBE.BIN": b"virtual card marker"}:
            raise ValueError("expected only plugin and inert marker on virtual card")
    if a.icount_shift is not None:
        cmd += ["-icount", "shift=%d,sleep=off" % a.icount_shift]
    env = dict(os.environ)
    if os.environ.get("FENESTRA_LLVM_BIN"):
        env["PATH"] = os.environ["FENESTRA_LLVM_BIN"] + ";" + env.get("PATH", "")
    err = open(run / "qemu-stderr.log", "wb")
    out = open(run / "qemu-stdout.log", "wb")
    p = subprocess.Popen(cmd, stdout=out, stderr=err, env=env, cwd=str(run))
    wbs = []
    failure = None
    try:
        q = None
        deadline = time.time() + 15
        while time.time() < deadline:
            try:
                q = Qmp(a.port)
                break
            except OSError:
                time.sleep(0.2)
        if q is None:
            print("QMP did not come up")
            return 2
        elapsed = 0.0
        while elapsed < a.seconds and p.poll() is None:
            step = min(1.0, a.seconds - elapsed)
            time.sleep(step)
            elapsed += step
            if a.snap_every and p.poll() is None and \
                    (elapsed % a.snap_every) < step:
                q.cmd("stop")
                regs = q.hmp("info registers")
                for line in regs.splitlines():
                    line = line.strip()
                    if line.startswith("PC="):
                        print("PC@%.0fs: %s" % (elapsed, line), flush=True)
                        break
                q.cmd("cont")
        if p.poll() is not None:
            print("QEMU exited early rc=%s -- see qemu-stderr.log" % p.returncode)
        else:
            if a.verify_plugin:
                try:
                    if a.virtual_action:
                        if "Z63_SAPP: volatile virtual EG" not in (run / "qemu-stderr.log").read_text(errors="replace"):
                            raise ValueError("missing volatile EG model")
                        q.cmd("stop")
                        initial = private / "before.bin"
                        q.cmd("pmemsave", val=0x840200000, size=0x100000, filename=initial.as_posix())
                        ensure_identity(find_whiteboards(initial.read_bytes(), 0x840200000))
                        q.cmd("cont")
                    verify_plugin(port, a.verify_plugin, data, a.check_plugin, a.virtual_action, a.test_card_write)
                except (OSError, ValueError, KeyError) as exc:
                    failure = str(exc)
                    print("SAPP verification failed", failure)
            q.cmd("stop")
            regs = q.hmp("info registers")
            pc = None
            for line in regs.splitlines():
                line = line.strip()
                if line.startswith("PC="):
                    pc = line.split("=", 1)[1].strip()
                    break
            print("PC:", pc)
            for line in regs.splitlines():
                line = line.strip()
                if line.startswith(("X09=", "X10=", "X11=", "X12=")):
                    print(" ", line)
            dump = run / "buffer-ext.bin"
            q.cmd("pmemsave", val=0x840200000, size=0x100000,
                  filename=str(dump).replace("\\", "/"))
            blob = dump.read_bytes()
            wbs = find_whiteboards(blob, 0x840200000)
            print("whiteboards:", json.dumps(wbs, indent=1))
            if a.check_plugin or a.virtual_action:
                try:
                    ensure_identity(wbs)
                except ValueError as exc:
                    failure = str(exc)
                    print(failure)
            if a.virtual_action and not failure:
                snapshot = private / "after.rom"
                q.cmd("pmemsave", val=0x40160000, size=(private / "private.rom").stat().st_size,
                      filename=snapshot.as_posix())
                print("SAPP private media", private)
            try:
                q.cmd("quit")
            except Exception:
                pass
        print("--- stderr tail ---")
        for line in (run / "qemu-stderr.log").read_text(
                "utf-8", "replace").splitlines()[-12:]:
            print(line)
    finally:
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
            p.wait()
        err.close()
        out.close()
    lines = (run / "qemu-stderr.log").read_text(errors="replace").splitlines()
    if check_media(wbs, lines, a.card is not None) or failure is not None:
        return 1
    if a.test_card_write:
        updated = exfat_files(private / "card.raw")
        renamed = (updated == {a.verify_plugin: data, "SAPPLED.BIN": b"virtual card marker"}
                   and any("Z63_SAPP_IO q=1 op=1 " in line for line in lines))
        print(f"SAPP marker rename verified={renamed}")
        return int(not renamed)
    if a.virtual_action:
        return check_changes(private, a.nand, a.original)
    return 0


def check_changes(private, nand, original):
    after = private / "after.rom"
    changed = not filecmp.cmp(private / "private.rom", after, shallow=False)
    history = (private / "nand.img").read_bytes().count(b"SAPHIST2")
    persisted = not filecmp.cmp(nand, private / "nand.img", shallow=False)
    restored = filecmp.cmp(original, after, shallow=False) if original else None
    print(f"SAPP EG_changed={changed} NAND_changed={persisted} SAPHIST2={history} restored={restored}")
    return 0 if changed and persisted and (restored if original else history) else 1


def check_media(wbs, lines, card):
    io = [line for line in lines if "Z63_SAPP_IO " in line]
    reads = sum("q=1 op=2 " in line and line.endswith("status=0") for line in io)
    writes = sum("q=1 op=1 " in line and line.endswith("status=0") for line in io)
    print(f"SAPP reads={reads} writes={writes}")
    ready = any(w["mount"] == w["boot_mount"] == 2 and (not card or w.get("card") == 4)
                for w in wbs)
    return 0 if ready and (not card or reads and all(x.endswith("status=0") for x in io)) else 1


if __name__ == "__main__":
    sys.exit(main())
