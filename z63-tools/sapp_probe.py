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
import json
import os
import socket
import struct
import subprocess
import sys
import time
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default=os.environ.get("FENESTRA_QEMU"))
    ap.add_argument("--sapp", required=True, help="local ZFlashCore SAPP-Z6III-*.bin (not in the repo)")
    ap.add_argument("--nand", required=True)
    ap.add_argument("--snor")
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
    run = Path(a.run_dir)
    run.mkdir(parents=True, exist_ok=True)
    # Never race another QEMU run.
    if subprocess.run(["powershell", "-NoProfile", "-Command",
                       "@(Get-Process *qemu* -ErrorAction SilentlyContinue).Count"],
                      capture_output=True, text=True).stdout.strip() != "0":
        sys.exit("another qemu process is running; refusing to start")
    mach = "nikon-z63,sapp=%s,nand=%s,mcu-peer=off,body-resume=off,power-off=continue" % (
        Path(a.sapp).as_posix(), Path(a.nand).as_posix())
    if a.snor:
        mach += ",snor-user=%s" % Path(a.snor).as_posix()
    if a.machine_extra:
        mach += "," + a.machine_extra
    cmd = [a.qemu, "-name", "z63sapp", "-machine", mach,
           "-cpu", "cortex-a53", "-smp", str(a.smp),
           "-display", "none", "-monitor", "none", "-serial", "null",
           "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % a.port,
           "-action", "shutdown=pause"]
    if a.icount_shift is not None:
        cmd += ["-icount", "shift=%d,sleep=off" % a.icount_shift]
    env = dict(os.environ)
    if os.environ.get("FENESTRA_LLVM_BIN"):
        env["PATH"] = os.environ["FENESTRA_LLVM_BIN"] + ";" + env.get("PATH", "")
    err = open(run / "qemu-stderr.log", "wb")
    out = open(run / "qemu-stdout.log", "wb")
    p = subprocess.Popen(cmd, stdout=out, stderr=err, env=env, cwd=str(run))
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
        err.close()
        out.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
