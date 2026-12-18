#!/usr/bin/env python3
"""Model checks for the line-A storage and playback work.

    model_checks.py sd     [components-dir]
    model_checks.py resize [components-dir]
    model_checks.py snor   [components-dir]

These drive the machine's MMIO through QEMU's gdbstub while the CPUs are
stopped. They prove the device models, not firmware behaviour:

  sd      a real sd-card on the RTOS SDHCI at 0x17820000 answers CMD0/CMD8/
          ACMD41/CMD2/CMD3/CMD9/CMD7/CMD16/CMD17; CID and CSD are non-zero
          and a 512-byte block matches the image.
  resize  the playback A1 route (0x15421100 +4 = 0x5001) scales NV16 from
          RAM into B1 (0x15432000) and raises both status words.
  snor    -machine snor-user-save=on writes an erase and a page program
          back to the file; a second boot reads the programmed bytes.

The SNOR check is deliberately model-level: on this tree the GUI never
starts and PTP does not enumerate, so no firmware settings-save path is
reachable. It must not be reported as an end-to-end settings test.
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import shutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QEMU = os.environ.get("QEMU", os.path.join(ROOT, "build",
                                           "qemu-system-aarch64.exe"))
RUN = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else
                      os.path.join(ROOT, "..", "qemu-z63", "run-win"))
EG = os.path.join(RUN, "<eg-image.bi>")
PORT = 41239


class Rsp:
    def __init__(self):
        self.sock = socket.create_connection(("127.0.0.1", PORT))
        self.buf = b""

    def _ack(self):
        while self.sock.recv(1) != b"+":
            pass

    def cmd(self, text):
        data = text.encode()
        self.sock.sendall(b"$" + data + b"#%02x" % (sum(data) & 0xff))
        self._ack()
        while True:
            end = self.buf.find(b"#")
            if end >= 0 and len(self.buf) >= end + 3:
                body = self.buf[self.buf.find(b"$") + 1:end]
                self.buf = self.buf[end + 3:]
                self.sock.sendall(b"+")
                return body.decode()
            self.buf += self.sock.recv(65536)

    def read(self, addr, size):
        return bytes.fromhex(self.cmd("m%x,%x" % (addr, size)))

    def write(self, addr, data):
        r = self.cmd("M%x,%x:%s" % (addr, len(data), data.hex()))
        if r != "OK":
            raise RuntimeError("gdbstub write at %#x: %s" % (addr, r))

    def w32(self, addr, value):
        self.write(addr, struct.pack("<I", value))

    def w16(self, addr, value):
        self.write(addr, struct.pack("<H", value))

    def r32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def run(self, ms):
        self.sock.sendall(b"$c#63")
        self._ack()
        time.sleep(ms / 1000)
        self.sock.sendall(b"\x03")
        while True:
            end = self.buf.find(b"#")
            if end >= 0 and len(self.buf) >= end + 3:
                body = self.buf[self.buf.find(b"$") + 1:end]
                self.buf = self.buf[end + 3:]
                self.sock.sendall(b"+")
                return body
            self.buf += self.sock.recv(65536)


def start(machine, extra=()):
    if not os.path.exists(QEMU):
        raise SystemExit("no %s -- build first" % QEMU)
    if not os.path.exists(EG):
        raise SystemExit("no %s" % EG)
    args = [QEMU, "-machine", machine, "-cpu", "cortex-a53", "-smp", "4",
            "-bios", EG, "-serial", "null", "-monitor", "none",
            "-display", "none", "-gdb", "tcp:127.0.0.1:%d" % PORT, "-S"]
    args += list(extra)
    proc = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    for _ in range(300):
        try:
            return proc, Rsp()
        except OSError:
            if proc.poll() is not None:
                raise SystemExit("qemu exited before the gdbstub opened")
            time.sleep(0.1)
    proc.kill()
    raise SystemExit("gdbstub did not open")


def check_sd():
    card = tempfile.NamedTemporaryFile(prefix="z63-sd-", suffix=".img",
                                       delete=False)
    card.write(b"\0" * (2 * 1024 * 1024))
    card.seek(0)
    card.write(bytes(range(64)))
    card.close()
    proc = rsp = None
    try:
        proc, rsp = start("nikon-z63,snor-user=" +
                          os.path.join(RUN, "snor_user.bin") +
                          ",storage-caps-stub=on",
                          ["-drive", "if=sd,format=raw,file=" + card.name])
        if not rsp.r32(0x17820024) & (1 << 16):
            raise SystemExit("SD: Present State says no card")
        rsp.w32(0x1782002c, 1)
        time.sleep(0.01)
        if not rsp.r32(0x1782002c) & 2:
            raise SystemExit("SD: clock did not stabilise")
        rsp.w32(0x1782002c, 7)
        rsp.write(0x17820029, b"\x0e")
        rsp.write(0x1782002e, b"\x0e")

        def command(index, arg, resp=2, data=False):
            rsp.w32(0x17820008, arg)
            rsp.w16(0x1782000e, (index << 8) | resp | (0x20 if data else 0))
            for _ in range(100):
                if not rsp.r32(0x17820024) & 1:
                    return
                time.sleep(0.001)
            raise SystemExit("SD: CMD%d did not complete" % index)

        command(0, 0, 0)
        command(8, 0x1aa)
        if rsp.r32(0x17820010) & 0xfff != 0x1aa:
            raise SystemExit("SD: CMD8 response is not 0x1aa")
        for _ in range(20):
            command(55, 0)
            command(41, 0x40ff8000)
            if rsp.r32(0x17820010) & (1 << 31):
                break
        else:
            raise SystemExit("SD: ACMD41 timed out")
        command(2, 0, 1)
        cid = rsp.read(0x17820010, 16)
        command(3, 0)
        rca = rsp.r32(0x17820010) >> 16
        command(9, rca << 16, 1)
        csd = rsp.read(0x17820010, 16)
        if not any(cid) or not any(csd):
            raise SystemExit("SD: empty CID/CSD")
        command(7, rca << 16, 3)
        command(16, 512)
        rsp.w16(0x17820004, 512)
        rsp.w16(0x17820006, 1)
        rsp.w16(0x1782000c, 0x12)
        command(17, 0, 2, True)
        for _ in range(1000):
            if rsp.r32(0x17820024) & (1 << 11):
                break
            time.sleep(0.001)
        else:
            raise SystemExit("SD: no buffer-read-ready")
        data = b"".join(rsp.read(0x17820020, 4) for _ in range(128))
        if data[:16] != bytes(range(16)):
            raise SystemExit("SD: block 0 does not match the image")
        print("PASS sd: CID %s CSD %s block0 %s" %
              (cid.hex(), csd.hex(), data[:16].hex()))
    finally:
        if proc:
            proc.kill()
            proc.wait()
        for _ in range(20):
            try:
                os.unlink(card.name)
                break
            except OSError:
                time.sleep(0.1)


def check_resize():
    proc = rsp = None
    try:
        proc, rsp = start("nikon-z63,z9-capture=on,z9-capture-raw=" +
                          os.path.join(RUN, "bars.raw"))
        sy, suv = 0xA00000000, 0xA00100000
        dy, duv = 0xA00200000, 0xA00300000
        rsp.write(sy, bytes(range(32)))
        rsp.write(suv, bytes((100 + i) & 0xff for i in range(32)))
        for addr, value in ((0x15421120, sy), (0x15421128, suv)):
            rsp.w32(addr, value & 0xffffffff)
            rsp.w32(addr + 4, value >> 32 & 0xf)
        for addr, value in ((0x15421138, 8), (0x1542113c, 8),
                            (0x1542114c, 8), (0x15421150, 4)):
            rsp.w32(addr, value)
        for addr, value in ((0x15432020, dy), (0x15432028, duv)):
            rsp.w32(addr, value & 0xffffffff)
            rsp.w32(addr + 4, value >> 32 & 0xf)
        for addr, value in ((0x15432038, 4), (0x1543204c, 4),
                            (0x15432050, 2)):
            rsp.w32(addr, value)
        rsp.w32(0x15421104, 0x5001)
        time.sleep(0.1)
        y = rsp.read(dy, 8)
        uv = rsp.read(duv, 8)
        if y != bytes((0, 2, 4, 6, 16, 18, 20, 22)):
            raise SystemExit("resize: Y is %s" % y.hex())
        if uv != bytes((100, 101, 104, 105, 116, 117, 120, 121)):
            raise SystemExit("resize: UV is %s" % uv.hex())
        if rsp.r32(0x1542111c) != 0x11 or rsp.r32(0x15432014) != 1:
            raise SystemExit("resize: status A1=%#x B1=%#x" %
                             (rsp.r32(0x1542111c), rsp.r32(0x15432014)))
        print("PASS resize: Y %s UV %s A1/B1 status 0x11/0x1" %
              (y.hex(), uv.hex()))
    finally:
        if proc:
            proc.kill()
            proc.wait()


def check_snor():
    src = os.path.join(RUN, "snor_user.bin")
    if not os.path.exists(src):
        raise SystemExit("no %s" % src)
    work = tempfile.NamedTemporaryFile(prefix="z63-snor-", suffix=".bin",
                                       delete=False)
    work.close()
    shutil.copyfile(src, work.name)
    off, media_off = 0x7fff000, 0x5980000
    flash_base, snor_va = 0x40000000, 0x45980000
    pattern = bytes(range(16))
    proc = rsp = None
    try:
        proc, rsp = start("nikon-z63,snor-user=" + work.name +
                          ",snor-user-save=on")
        rsp.w32(0x0e007090, 0x06000001)
        rsp.run(5)
        rsp.w32(0x0e007094, off)
        rsp.w32(0x0e007090, 0x210b0001)
        rsp.run(5)
        rsp.w32(0x0e007090, 0x06000001)
        rsp.run(5)
        for addr, value in ((0x00, 0x010000c9), (0x38, 0x0c010005),
                            (0x44, 4), (0x58, 0), (0x1c, off),
                            (0x78, off), (0x7c, len(pattern)), (0x80, 6)):
            rsp.w32(0x0e007000 + addr, value)
        rsp.w32(0x0e007070, 1)
        rsp.write(snor_va + off - media_off, pattern)
        rsp.run(5)
    finally:
        if proc:
            proc.kill()
            proc.wait()
    with open(work.name, "rb") as f:
        f.seek(off - media_off)
        if f.read(len(pattern)) != pattern:
            raise SystemExit("SNOR: write-back did not reach the file")
        f.seek(off - media_off + len(pattern))
        if f.read(16) != b"\xff" * 16:
            raise SystemExit("SNOR: erased tail is not 0xff")
    try:
        proc, rsp = start("nikon-z63,snor-user=" + work.name)
        if rsp.read(snor_va + off - media_off, len(pattern)) != pattern:
            raise SystemExit("SNOR: second boot did not read the bytes")
    finally:
        if proc:
            proc.kill()
            proc.wait()
        for _ in range(20):
            try:
                os.unlink(work.name)
                break
            except OSError:
                time.sleep(0.1)
    print("PASS snor: erase+program persisted and the second boot read %s" %
          pattern.hex())


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("sd", "resize", "snor"):
        raise SystemExit(__doc__)
    {"sd": check_sd, "resize": check_resize, "snor": check_snor}[sys.argv[1]]()


if __name__ == "__main__":
    main()
