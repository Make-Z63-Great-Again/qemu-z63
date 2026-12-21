# QEMU cold-boot helper

qemu-coldboot.ps1 builds a private virtual exFAT card from a package directory, boots the nikon-z63 QEMU model once, and prints the control-page result plus guest files written back to the card. exFAT is the default because the stock firmware's FAT32 directory-next skips 0x0F LFN entries and only returns 8.3 short names, while its exFAT branch returns UTF-16LE long names; Port's catalog matches module names against long names. Use -Fs fat32 (or --fs fat32) to build the older FAT32 card for comparison.

Exit code 0 means phase=4, result=0, no guest exception in serial.log, and a worker was observed for ordinary scenarios. module-fault-recovery allows worker_count=0 when recovery reaches phase 4.

The helper operates on files under -Work. It never addresses a physical drive and does not write camera Flash, NOR, NAND, or NVM. QEMU runs are serialized with FENESTRA_QEMU_LOCK.

## Prerequisites

- Python 3.10 or newer on PATH, or set FENESTRA_PYTHON
- pyfatfs installed in that Python environment
- A QEMU binary with the nikon-z63 machine model, set as FENESTRA_QEMU
- Private C2.01 fixtures, set as FENESTRA_FIXTURES
- A package directory containing FENESTRA/BOOT.BIN

The repository z63-tools/fenestra_flow.py is used by default. Override it with FENESTRA_FLOW when a compatible flow driver is supplied separately. Fixture contents and QEMU binaries stay outside the repository.

## Example

    $env:FENESTRA_QEMU = 'C:\path\to\qemu-system-aarch64.exe'
    $env:FENESTRA_FIXTURES = 'C:\path\to\fenestra-c201-fixtures'
    $env:FENESTRA_QEMU_LOCK = Join-Path $env:TEMP 'qemu-z63.lock'
    python -m pip install pyfatfs
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package

Optional scenarios are all-off-cold, all-on-cold, and module-fault-recovery.

    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -Scenario module-fault-recovery
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -InjectAppReady

-InjectAppReady waits until READY (phase=4), attaches the QEMU gdbstub, samples CPU0 until it is in its idle WFI loop, writes an APP_READY message (event 0x14) into the control page's writable alias and calls the stock Sysc system_dispatch(message, sync=1) from CPU0's idle context. It uses CPU0's own idle stack, returns through a hardware breakpoint at the control page, restores all registers, and detaches with "D;1" so QEMU resumes all vCPUs; it then waits for card writes and reads the post-dispatch state. For the d7f5a02 baseline this exposes the #29 fault as a guest serial Data abort (FAR=0x70001008, X24=0x401701c8) and the helper exits nonzero; fixed packages complete with no serial exception. This is diagnostic QEMU evidence only and does not establish real-camera acceptance.

Use -Keep to retain the generated virtual card and run files for inspection. Without it, large virtual disk artifacts are removed while JSON and logs remain.

## Result interpretation

| Result | Meaning |
| --- | --- |
| phase=4 stage=8 result=0 | Cold boot reached the completed phase |
| phase=2 stage=0 result=7 | Card mount timed out. Retry can distinguish host load noise from a repeatable failure |
| serial exception / fault29=true | Guest RTOS exception dump in run/serial.log; baseline d7f5a02 after APP_READY reports FAR=0x70001008, X24=0x401701c8 |
| phase=2 stage=1 result=10 | BOOT.BIN integrity validation failed |
| journal=3 worker_count=0 | The module-fault recovery path reached completion without normal module workers |

All results from this helper are QEMU evidence. They must be reported separately from physical-camera acceptance.
