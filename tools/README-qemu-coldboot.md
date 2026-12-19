# QEMU cold-boot helper

qemu-coldboot.ps1 builds a private virtual FAT32 card from a package directory, boots the nikon-z63 QEMU model once, and prints the control-page result plus guest files written back to the card. Exit code 0 means phase=4, result=0, and a worker was observed for ordinary scenarios. module-fault-recovery allows worker_count=0 when recovery reaches phase 4.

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
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -InjectAppReady -Master 0

-InjectAppReady uses the QEMU gdbstub to call the stock APP_READY dispatch after READY. It is diagnostic evidence for the injected path. It does not establish real-camera acceptance or prove card writeback when the guest is stopped in an arbitrary task context.

Use -Keep to retain the generated virtual card and run files for inspection. Without it, large virtual disk artifacts are removed while JSON and logs remain.

## Result interpretation

| Result | Meaning |
| --- | --- |
| phase=4 stage=8 result=0 | Cold boot reached the completed phase |
| phase=2 stage=0 result=7 | Card mount timed out. Retry can distinguish host load noise from a repeatable failure |
| phase=2 stage=1 result=10 | BOOT.BIN integrity validation failed |
| journal=3 worker_count=0 | The module-fault recovery path reached completion without normal module workers |

All results from this helper are QEMU evidence. They must be reported separately from physical-camera acceptance.
