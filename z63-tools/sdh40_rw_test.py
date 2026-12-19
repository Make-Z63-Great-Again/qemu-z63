#!/usr/bin/env python3
"""Run a tiny AArch64 guest that issues UHS-II CMD18/CMD25 to the SDH40
register file, then verify the written block landed in the SD image."""
import argparse
import os
import shutil
import subprocess
import time
from pathlib import Path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--sd-image", required=True)
    ap.add_argument("--run-dir", required=True)
    cargo_rustc = Path.home() / ".cargo" / "bin" / "rustc.exe"
    ap.add_argument("--rustc",
                    default=str(cargo_rustc) if cargo_rustc.exists() else "rustc")
    a = ap.parse_args()
    here = Path(__file__).resolve().parent
    run = Path(a.run_dir)
    run.mkdir(parents=True, exist_ok=True)
    blob = run / "sdh40-test.bin"
    subprocess.check_call([
        a.rustc, "--target", "aarch64-unknown-none", "-C", "panic=abort",
        "-C", "link-arg=-T", "-C", f"link-arg={here / 'sdh40-test.ld'}",
        "-C", "link-arg=--oformat=binary", "-o", str(blob),
        str(here / "sdh40-test.rs"),
    ])
    disk = run / "sdh40-image.raw"
    shutil.copyfile(a.sd_image, disk)
    cmd = [
        a.qemu, "-machine",
        "nikon-z63,sd-card=on,sdh40-uhs2=on,mcu-peer=off,"
        "body-resume=off,power-off=continue",
        "-cpu", "cortex-a53", "-smp", "1", "-bios", str(blob),
        "-drive", f"if=sd,file={disk},format=raw",
        "-display", "none", "-monitor", "none", "-serial", "null",
    ]
    env = dict(os.environ)
    if os.environ.get("FENESTRA_LLVM_BIN"):
        env["PATH"] = os.environ["FENESTRA_LLVM_BIN"] + ";" + env.get("PATH", "")
    p = subprocess.Popen(cmd, env=env)
    try:
        time.sleep(2)
    finally:
        p.kill()
        p.wait(timeout=5)
    data = disk.read_bytes()
    ok = data[:512] == data[0x2000:0x2200]
    print("SDH40 CMD18->CMD25 read/write parity:", ok)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
