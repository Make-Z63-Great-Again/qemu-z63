# QEMU cold-boot helper

qemu-coldboot.ps1 builds a private virtual FAT32 card from a package directory, boots the nikon-z63 QEMU model once, and prints the control-page result plus guest files written back to the card. Exit code 0 means phase=4, result=0, no serial exception, and either the requested worker count (`-ExpectWorkers`) or at least one worker for ordinary scenarios. `module-fault-recovery` allows worker_count=0 when recovery reaches phase 4.

The helper operates on files under -Work. It never addresses a physical drive and does not write camera Flash, NOR, NAND, or NVM. QEMU runs are serialized with FENESTRA_QEMU_LOCK.

## What the result checks

- Full card content: every file from the package tree is read back from the generated FAT32 image before boot; `card.missing` and `card.size_or_bytes_mismatch` must be empty. After boot the helper also reports `card_unexpected_changes` for non-mutable files.
- Module inventory: `card.wlms_83` lists `.wlm` files whose names fit 8.3. The stock catalog only loads those in QEMU (three in the current owner pack: `cfgmenu`, `compose`, `r3d_ne`); long LFN `.wlm` names are skipped by the simulator catalog and recorded in `card.wlms_long_for_catalog`. When testing a catalog fix with short names, pass the exact expected count with `-ExpectWorkers N`.
- Multi-core and blocking: `info cpus` and per-vCPU PC/SP/LR/PSTATE are sampled before and after APP_READY with `-InjectAppReady`. `deferred_startup_stalled` is true when `activation_pending` is set but neither maintenance ticks nor workers advance during the settle window.
- Cache/MMU attributes: `sysregs` reads `SCTLR_EL1`, `TCR_EL1`, `TTBR0_EL1`, `TTBR1_EL1`, `MAIR_EL1`, `CPACR_EL1` and `VBAR_EL1` from CPUs 0-2 through QEMU's gdbstub system-register feature; `sysregs_decoded` decodes M/A/C/I/WXN, TCR geometry and MAIR. `mmu_context` reports the live stock `FxNativeMmuContext` roots/pool/flags.
- Serial exceptions and power-off: any `**** !! exception !! ****` in `run/serial.log` fails the run even when the control page reached phase 4; PC, FAR, ESR, task and stack head are copied to `serial.exception`. `qemu_err.power_off` records a stock `Z63_POWER` drop.
- Timing: `timing.host_seconds`, `timing.host_ready_seconds`, `timing.settle_seconds` and the sampled `inject.samples` show whether progress continued after APP_READY; stock standby can power down a slow/contended boot. `-Icount 0` ties QEMU's virtual clock to executed instructions, avoiding false phase=2 mount timeouts when another QEMU or a busy host steals vCPU time; use it for repeatable A/B checks, and wall-clock mode when studying standby/timeout sensitivity itself.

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
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -InjectAppReady -SettleSec 4 -ExpectWorkers 3
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -ExpectWorkers 15
    & .\tools\qemu-coldboot.ps1 -Pkg C:\path\to\package -InjectAppReady -SettleSec 3 -ExpectWorkers 3 -Icount 0

-InjectAppReady uses the QEMU gdbstub to call the stock APP_READY dispatch after READY. It is diagnostic evidence for the injected path. It does not establish real-camera acceptance or prove card writeback when the guest is stopped in an arbitrary task context.

-Hotplug ejects/reinserts the virtual CFexpress card after APP_READY and injects CardMountComplete (0x19). -ProbeDiag additionally calls the stock PrFILE2 service to write/read `FENESTRA\DIAG.TXT`; keep it opt-in because direct file-service calls from an injected context can race a live FILESRV task. -Style accepted and -MachineExtra pass through to fenestra_flow.py.

## Card pitfalls

- A stale `FENESTRA\B_236BBD.FLG` on a normal cold card makes the stock firmware stop at phase=2 gate=0x200 until module-fault-recovery. The helper reports `card.package_running_flag` and fails normal scenarios if the package itself carries that flag.
- QEMU never dispatches APP_READY from the stock firmware by itself. A package that defers worker startup to APP_READY (the d7f5a02 Port) therefore shows worker_count=0 without `-InjectAppReady`; use the injection and a settle window to expose post-APP_READY crashes or stalled tasks.

Use -Keep to retain the generated virtual card and run files for inspection. Without it, large virtual disk artifacts are removed while JSON and logs remain.

## Result interpretation

| Result | Meaning |
| --- | --- |
| phase=4 stage=8 result=0 | Cold boot reached the completed phase |
| phase=2 stage=0 result=7 | Card mount timed out. Retry can distinguish host load noise from a repeatable failure |
| phase=2 stage=1 result=10 | BOOT.BIN integrity validation failed |
| journal=3 worker_count=0 | The module-fault recovery path reached completion without normal module workers |
| serial.exception non-null | Guest exception (PC/FAR/ESR recorded). Even a phase=4 result fails |
| deferred_startup_stalled=true | APP_READY latched but deferred settings/worker startup made no progress |
| qemu_err.power_off non-null | Stock firmware dropped power-hold; a slow or contended boot did not finish before standby |

All results from this helper are QEMU evidence. They must be reported separately from physical-camera acceptance.
