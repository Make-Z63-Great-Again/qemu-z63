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

    $env:FENESTRA_QEMU = (Resolve-Path ..\bin\qemu-system-aarch64.exe).Path
    $env:FENESTRA_FIXTURES = (Resolve-Path ..\fenestra-c201-fixtures).Path
    $env:FENESTRA_QEMU_LOCK = Join-Path $env:TEMP 'qemu-z63.lock'
    python -m pip install pyfatfs
    & .\tools\qemu-coldboot.ps1 -Pkg .\package

Optional scenarios are all-off-cold, all-on-cold, and module-fault-recovery.

    & .\tools\qemu-coldboot.ps1 -Pkg .\package -Scenario module-fault-recovery
    & .\tools\qemu-coldboot.ps1 -Pkg .\package -InjectAppReady

-InjectAppReady waits until READY (phase=4), attaches the QEMU gdbstub, samples CPU0 until it is in its idle WFI loop, writes an APP_READY message (event 0x14) into the control page's writable alias and calls the stock Sysc system_dispatch(message, sync=1) from CPU0's idle context. It uses CPU0's own idle stack, returns through a hardware breakpoint at the control page, restores all registers, and detaches with "D;1" so QEMU resumes all vCPUs; it then waits for card writes and reads the post-dispatch state. For the d7f5a02 baseline this exposes the #29 fault as a guest serial Data abort (FAR=0x70001008, X24=0x401701c8) and the helper exits nonzero; fixed packages complete with no serial exception. This is diagnostic QEMU evidence only and does not establish real-camera acceptance.

Use -Keep to retain the generated virtual card and run files for inspection. Without it, large virtual disk artifacts are removed while JSON and logs remain.

## Port v3 and retained-RTOS wake

Use the Port v3 probe for a C2.01 package with an asynchronous loader. It accepts a
BOOTPKG-only card, including packages without loose WLM files. Supply the matching
loader explicitly when it differs from the fixture. FENESTRA_Z63_ORIGINAL can
select the stock image when the fixture directory contains multiple candidates.

    & .\tools\qemu-coldboot.ps1 -Pkg $pkg -Loader $loader -PortV3 -Icount 0 -Fs fat32 -ExpectWorkers 7
    & .\tools\qemu-coldboot.ps1 -Pkg $pkg -Loader $loader -WarmCycles 2 -PortElf $elf -Icount 0 -Fs fat32 -ExpectWorkers 7
    & .\tools\qemu-coldboot.ps1 -Pkg $pkg -Loader $loader -WarmCycles 1 -PortElf $elf -Icount 0 -Fs fat32 -ExpectWorkers 7 -ShutdownDuringLoad

Use the module count of the test package. The examples use a seven-worker bundle.
The PowerShell wrapper holds the shared lock for each run. The Python equivalents
are --loader, --port-v3, --warm-cycles, --port-elf and --shutdown-during-load.
Direct Python callers must already own the lock.

- **Cold boot.** Wait for the loader's APP_READY and check Core startup, Port,
  Setup attachment and each worker in guest DDR. The legacy worker word can be
  4294967295 on v3. A missing, duplicate, faulted or stopped worker fails even
  when the loader reaches phase 4 and accepts the whole catalog. Check again
  after the settle interval (10 seconds by default). If BOOTREC is present,
  check its generation and each load, worker and menu result.
- **Warm cycles.** The option implies the v3 probe. Provide the exact Port ELF
  and adjacent build.json, or set FENESTRA_PORT_ELF. The tool uses llvm-nm,
  validates package hashes and live call sites, then uses the loopback GDB stub
  to dispatch Sysc 8 in a separate RTOS task and Sysc 16 in the same running VM.
  Each shutdown must complete its own epoch, detach the menu and park the workers.
  Each wake must advance warm_count once and restore the expected workers and menu.
- **During loading.** The first shutdown targets Port phase 1 before the expected
  worker count is reached. A missed window fails. The loader may retain stage 9,
  result 13 after this deliberate interruption. Only a verified recovery in this
  mode can pass with those latched values. Time to READY is unavailable if the
  first shutdown preceded READY.

Inspect coldboot.json under port_v3 for cold, cycles[].off, cycles[].resumed,
final and any bootrec_errors. Worker entries are [phase, error], with 2 active
and 4 parked. A missing report is not evidence of card writes. Only the checked
FNP1 v3 layouts with worker modules are supported. Resident-only modules and
unrecognized layouts are not accepted. Wake needs the retained-RTOS layout.
These are injected lifecycle events. MCU power switching, full system reset,
physical persistence and camera behavior remain unverified.

    python -B -m unittest discover -s tools -p test_port_v3.py

## Result interpretation

| Result | Meaning |
| --- | --- |
| phase=4 stage=8 result=0 | Cold boot reached the completed phase |
| phase=2 stage=0 result=7 | Card mount timed out. Retry can distinguish host load noise from a repeatable failure |
| serial exception / fault29=true | Guest RTOS exception dump in run/serial.log; baseline d7f5a02 after APP_READY reports FAR=0x70001008, X24=0x401701c8 |
| phase=2 stage=1 result=10 | BOOT.BIN integrity validation failed |
| journal=3 worker_count=0 | The module-fault recovery path reached completion without normal module workers |

All results from this helper are QEMU evidence. They must be reported separately from physical-camera acceptance.

## Legacy Port incident replay

replay-incidents.ps1 boots a package once and replays incidents that already happened on the camera. It is the acceptance step after a cold boot passes: same QEMU lock, one extra boot (about one to two minutes); every check shares that one boot, so cost does not grow with the number of checks.

    python -B tools\port_offs.py --src <M6GA-Fenestra tree of the package's Port> --out offs.json
    & .\tools\replay-incidents.ps1 -Pkg .\package -Offs offs.json
    & .\tools\replay-incidents.ps1 -Pkg .\fixed-package -Offs offs.json -Full -Red .\red-samples -Green .\fixed-package

The default scenario is the camera's: nothing is ready until the SET-UP menu opens and Port finishes APP_READY from there (BOOTREC `ar_src=3`). `-Mode inject` is qemu-coldboot's `-InjectAppReady` (ar_src=1); the boot-timing check is reported red there on purpose, because the camera never readies that early.

| Check | Red when | Evidence read |
| --- | --- | --- |
| c1 boot timing | ready before the menu opened, or `ar_src` is not 3 | `fx_z63_port_app_ready_src()` before and after the SET-UP menu opens |
| c4 file names | a non-manifest file under FENESTRA is not 8.3, or the card is not exFAT | package tree |
| c5 missing plugin | a manifest names a file that is not on the card, or a plugin did not start | manifests, Port's per-plugin startup record |
| c6 plugin heap | `heap_reserved` crosses 4 MiB or a plugin is refused for budget | Port's `heap_reserved` and per-plugin `layout.bytes + 4096 + sizeof(worker)` |
| c7 effect | a menu click does not change the camera-side hook word | `state->h265_hook`, `state->nraw_hook` after clicking `h265.t60` and `nraw.fine` |
| c3 shutdown | the shutdown event does not restore the journaled pages | `k_page_undo`, phase, control page after stock event 8 |

`-Full` compares each red package in `-Red` (named `red-<check>-<what>`) with `-Green`: that check must be red on the first and green on the second.

The Port ELF has no debug info, so replay-incidents.py reads symbols from the package's own `port.elf` (`FENESTRA_PORT_ELF` or `port\port.elf` beside the package) and the struct layout from `offs.json`, compiled from the source tree that built it. A package without a matching Port ELF is refused.

Two incidents remain unsupported in the legacy replay. The v3 probe above covers retained-RTOS wake separately.

- Card speed. Block throttling cannot reproduce the camera's file-open cost. The timeout check reads BOOTREC and reports individual WLM rows with rc=7 even when the summary says timed_out=0. A timeout alone does not establish its cause.
- Warm reboot. Legacy replay checks shutdown page restore and sets warm_supported to null. Use the separate -ResetCycles probe to measure a real system reset.

Sensor readout, image quality and encoding cannot be replayed at all; they need the camera.

## C2.01 opt-in parity probes

See [the parity runbook](../docs/p0-parity.md) for the full-tree patches,
commands, observed failures and limits. The coldboot and replay wrappers both
accept `-Populated`, `-IoProfile trace|delay`, `-IoBudget 'commands,bytes[,ms]'`,
`-MTTCG`, `-Watchdog` and `-ResetCycles`. Coldboot also accepts `-AuditStacks`.
Use separate work directories for each run. Compare like-for-like settle times.
