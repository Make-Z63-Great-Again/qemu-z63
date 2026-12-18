#!/usr/bin/env python3
"""Drive the record button's model-side movie sink and check its container.

    movie_test.py <run-dir> [<qemu>]

This is the test for -machine movie-out=.  It boots the board just far
enough for the machine to exist, then uses the same QMP key interface a
user or z63ui would: lever=video, hold movie, release movie.  The sink is
expected to create a QuickTime/ISO-BMFF file, grow it while the key is
held, and finalize it with a moov index.

What this does NOT test: the RTOS's own CMovieFileService, the card's
FAT/exFAT writer, or LaMainApp's record state machine.  Those need the
camera GUI, which does not start on this tree (the RTOS never publishes
share_mem).  See docs/plan.md and hw/arm/nikon-z63-movie.h.
"""
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_QEMU = ROOT / "build" / "qemu-system-aarch64.exe"
RUN_WIN = Path("<path>")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def qmp(port):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    f = s.makefile("rwb", 0)
    f.readline()

    def cmd(execute, **args):
        f.write((json.dumps({"execute": execute, "arguments": args}) +
                 "\n").encode())
        while True:
            reply = json.loads(f.readline())
            if "return" in reply:
                return reply["return"]
            if "error" in reply:
                raise RuntimeError(reply["error"])

    cmd("qmp_capabilities")
    return cmd, s


def boxes(data):
    out = []
    off = 0
    while off + 8 <= len(data):
        size, kind = struct.unpack_from(">I4s", data, off)
        if size < 8 or off + size > len(data):
            raise AssertionError("bad box %r at %d" % (kind, off))
        out.append((kind.decode("latin1"), off, size))
        off += size
    return out


def main():
    run = Path(sys.argv[1] if len(sys.argv) > 1 else
               tempfile.mkdtemp(prefix="z63-movie-"))
    qemu = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_QEMU
    run.mkdir(parents=True, exist_ok=True)
    movie = run / "DSC_9001.MOV"
    log = run / "movie-qemu.log"
    port = free_port()
    if movie.exists():
        movie.unlink()
    env = dict(os.environ)
    env["PATH"] = os.environ.get("Z63_TOOLCHAIN_BIN", "") + os.pathsep + env.get("PATH", "")
    cmdline = [
        str(qemu), "-name", "z63-movie-test",
        "-machine",
        "nikon-z63,snor-user=%s,mcu-keys=lever=video,"
        "movie-out=%s,power-off=continue" %
        ((RUN_WIN / "snor_user.bin").as_posix(), movie.as_posix()),
        "-cpu", "cortex-a53", "-smp", "4",
        "-bios", (RUN_WIN / "<eg-image.bi>").as_posix(),
        "-serial", "null", "-display", "none", "-monitor", "none",
        "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % port,
    ]
    with open(log, "wb") as lf:
        p = subprocess.Popen(cmdline, stdout=lf, stderr=subprocess.STDOUT,
                             env=env)
    try:
        deadline = time.time() + 10
        while True:
            try:
                q, s = qmp(port)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.1)
        # The command line already set lever=video; hold the record button.
        q("qom-set", path="/machine", property="mcu-keys", value="movie")
        time.sleep(1.0)
        first = movie.stat().st_size
        time.sleep(2.0)
        grown = movie.stat().st_size
        q("qom-set", path="/machine", property="mcu-keys", value="")
        time.sleep(1.0)
        final = movie.stat().st_size
        s.close()
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    data = movie.read_bytes()
    top = boxes(data)
    kinds = [b[0] for b in top]
    assert kinds[:2] == ["ftyp", "mdat"], kinds
    assert "moov" in kinds, kinds
    mdat = next(b for b in top if b[0] == "mdat")
    assert mdat[2] == len(data) - mdat[1] - next(
        b[2] for b in top if b[0] == "moov"), "mdat does not end at moov"
    assert first > 24 and grown > first and final > grown, (first, grown, final)
    print("PASS: %s ftyp=%d mdat=%d moov=%d sizes %d -> %d -> %d" %
          (movie, *[b[2] for b in top[:2]], next(b[2] for b in top
                                               if b[0] == "moov"),
           first, grown, final))


if __name__ == "__main__":
    main()
