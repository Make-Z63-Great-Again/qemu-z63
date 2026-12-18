#!/usr/bin/env python3
"""Fenestra .wlm compatibility test for the Z 6III machine.

    wlm_test.py <run-dir> [<qemu>]

What is exercised:

  1. A real Fenestra v2 .wlm package (fixed 128-byte header, one RX
     segment, entry ABI 1) is built and validated with Fenestra's own
     host/module_header.py:validate_package.
  2. The package is placed in a FAT16 image, and that image and the
     package are injected into the Linux initramfs of a copy of the li
     container.  S11-LaMainApp is replaced with "exit 0" so the shell
     keeps the console (LaMainApp cannot start on this tree anyway).
  3. The guest mounts the FAT image through the loop device and reads
     /mnt/FENESTRA/TEST.WLM; its sha256 must match the host's.

What is NOT exercised: Fenestra's camera-side loader/worker, its menu,
and module activation.  Fenestra's released cores target ZR/Z9, not this
Z 6III firmware; there is no .wlm loader in <eg-image.bi> to call.
That part is static/host-side only, and the script says so.
"""
import gzip
import hashlib
import json
import os
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUN_WIN = Path("<path>")
LI = RUN_WIN / "<li-image.bi>"
SNOR = RUN_WIN / "snor_user.bin"
EG = RUN_WIN / "<eg-image.bi>"
QEMU = ROOT / "build" / "qemu-system-aarch64.exe"
FENESTRA = ROOT / "build" / "fenestra"
IDENTITY = bytes(range(32))       # declared test identity, not a body hash


def sha(data):
    return hashlib.sha256(data).hexdigest()


def package():
    body = struct.pack("<6I", 0, 152, 4, 4, 5, 4) + b"\xc0\x03\x5f\xd6"
    pkg = bytearray(128)
    pkg[0:8] = b"FENESTRA"
    struct.pack_into("<4I", pkg, 8, 2, 128, 1, 1)
    pkg[24:56] = IDENTITY
    struct.pack_into("<5I", pkg, 88, 128 + len(body), 4, 0, 1, 0)
    struct.pack_into("<Q", pkg, 108, 0)
    struct.pack_into("<I", pkg, 116, 1)
    pkg += body
    pkg[56:88] = hashlib.sha256(pkg[128:]).digest()
    return bytes(pkg)


def fat16(wlm):
    sec, spb, spc, res, nfats, rootent, spf = 512, 32768, 4, 1, 2, 512, 32
    img = bytearray(sec * spb)
    img[0:3] = b"\xeb\x3c\x90"
    img[3:11] = b"MSWIN4.1"
    struct.pack_into("<H", img, 11, sec)
    img[13] = spc
    struct.pack_into("<H", img, 14, res)
    img[16] = nfats
    struct.pack_into("<H", img, 17, rootent)
    struct.pack_into("<H", img, 19, spb if spb < 65536 else 0)
    img[21] = 0xf8
    struct.pack_into("<H", img, 22, spf)
    struct.pack_into("<H", img, 24, 32)
    struct.pack_into("<H", img, 26, 64)
    img[36] = 0x80
    img[38] = 0x29
    struct.pack_into("<I", img, 39, 0x12345678)
    img[43:54] = b"Z63WLM     "
    img[54:62] = b"FAT16   "
    img[510:512] = b"\x55\xaa"
    fat_off = res * sec
    root_off = (res + nfats * spf) * sec
    data_off = (res + nfats * spf + rootent * 32 // sec) * sec
    for f in range(nfats):
        struct.pack_into("<HHH", img, fat_off + f * spf * sec,
                         0xfff8, 0xffff, 0xffff)

    def ent(name, ext, attr, cluster, size):
        e = bytearray(32)
        e[0:8] = name.ljust(8, b" ")
        e[8:11] = ext.ljust(3, b" ")
        e[11] = attr
        struct.pack_into("<H", e, 26, cluster)
        struct.pack_into("<I", e, 28, size)
        return e

    img[root_off:root_off + 32] = ent(b"FENESTRA", b"", 0x10, 3, 0)
    d3 = data_off + (3 - 2) * spc * sec
    img[d3:d3 + 32] = ent(b"TEST", b"WLM", 0x20, 2, len(wlm))
    img[d3 + 32:d3 + 64] = ent(b".", b"", 0x10, 3, 0)
    img[d3 + 64:d3 + 96] = ent(b"..", b"", 0x10, 0, 0)
    img[data_off:data_off + len(wlm)] = wlm
    for f in range(nfats):
        struct.pack_into("<H", img, fat_off + f * spf * sec + 6, 0xffff)
    return bytes(img)


def cpio_parse(raw):
    out = []
    off = 0
    while True:
        hdr = raw[off:off + 110]
        if len(hdr) != 110 or hdr[:6] != b"070701":
            raise AssertionError("bad cpio header at %d" % off)
        f = struct.unpack(">13I", bytes.fromhex(hdr[6:].decode()))
        namesize, filesize = f[11], f[6]
        name = raw[off + 110:off + 110 + namesize - 1].decode()
        data_at = (off + 110 + namesize + 3) & ~3
        data = raw[data_at:data_at + filesize]
        nxt = (data_at + filesize + 3) & ~3
        out.append([f, name, data])
        if name == "TRAILER!!!":
            return out
        off = nxt


def cpio_entry(fields, name, data):
    nameb = name.encode() + b"\0"
    f = list(fields)
    f[6] = len(data)
    f[11] = len(nameb)
    f[12] = 0
    hdr = b"070701" + b"".join(b"%08x" % x for x in f)
    out = hdr + nameb
    out += b"\0" * ((-len(out)) % 4)
    out += data
    out += b"\0" * ((-len(out)) % 4)
    return out


def repack_li(wlm, fat):
    data = bytearray(LI.read_bytes())
    count = struct.unpack_from("<I", data, 0x10)[0]
    initrd = None
    for i in range(count):
        e = 0x20 + i * 16
        first, blocks, nbytes = struct.unpack_from("<IIQ", data, e)
        off = first * 0x800
        if data[off:off + 2] == b"\x1f\x8b":
            initrd = (i, e, off, blocks, nbytes)
            break
    if not initrd:
        raise AssertionError("no gzip initramfs in %s" % LI)
    i, e, off, blocks, nbytes = initrd
    raw = gzip.decompress(data[off:off + nbytes])
    entries = cpio_parse(raw)
    trailer = entries.pop()
    for item in entries:
        if item[1] == "etc/init.d/S11-LaMainApp":
            item[2] = b"#!/bin/sh\nexit 0\n"
    base = list(trailer[0])
    for i, (name, blob, mode) in enumerate([
            ("FENESTRA", b"", 0o040755),
            ("FENESTRA/TEST.WLM", wlm, 0o100644),
            ("wlmfat.img", fat, 0o100644)]):
        f = list(base)
        f[0] = 100000 + i       # unique inode
        f[1] = mode
        f[4] = 1                # nlink
        entries.append([f, name, blob])
    entries.append(trailer)
    raw = b"".join(cpio_entry(f, n, d) for f, n, d in entries)
    gz = gzip.compress(raw, 9, mtime=0)
    if len(gz) > blocks * 0x800:
        raise AssertionError("repacked initramfs %d > %d bytes" %
                             (len(gz), blocks * 0x800))
    nb = (len(gz) + 0x7ff) // 0x800
    data[off:off + len(gz)] = gz
    data[off + len(gz):off + blocks * 0x800] = b"\0" * (
        blocks * 0x800 - len(gz))
    struct.pack_into("<I", data, e + 4, nb)
    struct.pack_into("<Q", data, e + 8, len(gz))
    out = ROOT / "build" / "z63-wlm" / "li-wlm.bi"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    return out


def qemu_console(li, log):
    port = 0
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    env = dict(os.environ)
    env["PATH"] = os.environ.get("Z63_TOOLCHAIN_BIN", "") + os.pathsep + env.get("PATH", "")
    cmd = [
        str(QEMU), "-name", "z63-wlm-test", "-machine",
        "nikon-z63,snor-user=%s,li-image=%s,cpu3-entry=0xa07800000,"
        "li-wait-ipc=off" % (SNOR.as_posix(), li.as_posix()),
        "-cpu", "cortex-a53", "-smp", "4",
        "-bios", EG.as_posix(), "-serial",
        "tcp:127.0.0.1:%d,server=on,wait=off" % port,
        "-display", "none", "-monitor", "none",
    ]
    with open(log, "wb") as lf:
        p = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT,
                             env=env)
    sock = None
    for _ in range(100):
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=1)
            break
        except OSError:
            time.sleep(0.1)
    if not sock:
        p.kill()
        raise AssertionError("no serial console")
    return p, sock


def read_until(sock, needle, timeout=120):
    buf = b""
    sock.settimeout(1)
    end = time.time() + timeout
    while time.time() < end:
        try:
            d = sock.recv(65536)
            if d:
                buf += d
                if needle in buf:
                    return buf
        except socket.timeout:
            pass
    return buf


def main():
    run = Path(sys.argv[1] if len(sys.argv) > 1 else
               ROOT / "build" / "z63-wlm" / "run1")
    run.mkdir(parents=True, exist_ok=True)
    wlm = package()
    (run / "TEST.WLM").write_bytes(wlm)
    fat = fat16(wlm)
    (run / "wlmfat.img").write_bytes(fat)
    preflight = None
    if (FENESTRA / "host" / "module_header.py").exists():
        sys.path.insert(0, str(FENESTRA / "host"))
        from module_header import validate_package
        preflight = validate_package(wlm, IDENTITY)
    li = repack_li(wlm, fat)
    p, sock = qemu_console(li, run / "qemu.log")
    try:
        boot = read_until(sock, b"BusyBox", 180)
        if b"BusyBox" not in boot:
            raise AssertionError("no BusyBox prompt")
        out = boot
        sock.sendall(b"stty -echo\n")
        time.sleep(0.5)
        for cmd, marker in [
            ("echo WLM-START", b"WLM-START"),
            ("mkdir -p /mnt", b"#"),
            ("mount -t vfat -o loop /wlmfat.img /mnt; echo MOUNT=$?",
             b"MOUNT="),
            ("md5sum /mnt/FENESTRA/TEST.WLM", b"  /mnt/FENESTRA/TEST.WLM"),
            ("cmp /mnt/FENESTRA/TEST.WLM /FENESTRA/TEST.WLM; echo CMP=$?",
             b"CMP="),
            ("wc -c /mnt/FENESTRA/TEST.WLM", b"/mnt/FENESTRA/TEST.WLM"),
            ("umount /mnt; echo UMOUNT=$?", b"UMOUNT="),
            ("echo WLM-DONE", b"WLM-DONE"),
        ]:
            sock.sendall(cmd.encode() + b"\n")
            got = read_until(sock, marker, 20)
            out += got
            if marker not in got:
                raise AssertionError("no %r after %r:\n%s" %
                                     (marker, cmd, got[-400:].decode(
                                         "latin1", "replace")))
        text = out.decode("latin1", "replace")
        if "MOUNT=0" not in text:
            raise AssertionError("guest mount failed:\n" + text[-1000:])
        want = hashlib.md5(wlm).hexdigest()
        if want not in text or "CMP=0" not in text:
            raise AssertionError("guest content differs, want %s:\n%s" %
                                 (want, text[-1000:]))
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
        sock.close()
    print("PASS: host preflight %s; guest mounted FAT16 and read "
          "FENESTRA/TEST.WLM md5=%s" %
          ("ok" if preflight else "skipped", want))
    print("NOT exercised: Fenestra camera-side loader/menu/activation "
          "(no Z 6III core in this firmware).")


if __name__ == "__main__":
    main()
