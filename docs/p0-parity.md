# C2.01 offline parity probes

These are opt-in experiments. No camera or physical media were used. Set the
private variables described in [coldboot](../tools/README-qemu-coldboot.md),
including a shared `FENESTRA_QEMU_LOCK`. Use the PowerShell wrappers for
exclusive access. Keep all media, traces, dumps and run directories private.

## Build and host checks

The sync tree omits the full NVMe controller and direct-entry SAPP machine.
Apply the two patches to a **separate full QEMU parity checkout** with the
monolithic machine at revision `c2edccb`. The split model in this repository
also carries the reset changes in `nikon-z63-linux.c` and its internal header.
Do not apply both forms of the reset change to the same source file.

```powershell
$sync = (Get-Location).Path
$patches = @("$sync/hw/nvme/io-profile.patch", "$sync/hw/arm/nikon-z63-parity.patch")
git -C $full apply --check @patches
git -C $full apply @patches
# In an already configured aarch64-softmmu build directory
ninja -C "$full/build" -j 4 qemu-system-aarch64.exe
python -B -m unittest discover -s tools
```

The measured binary was incrementally compiled and linked in an isolated
checkout with unchanged objects from a configured build. Both patches were
applied to clean source files and compared with the compiled sources. The
split machine was not linked separately. Background references are
`EG_SYSTEM_RUNTIME` and `STORAGE_PLAYBACK`.

## Q1. Card and I/O budget

Use private r8 and r9 package directories for `$r8` and `$r9`. For the font
comparison, stage the matching gated benchmark configuration, journal and
font assets in private copies of the control and embedded packages. Use the
same enabled features and expected worker count on both sides.

```powershell
$boot = @{ Loader=$loader; PortV3=$true; TimeoutSec=65; SettleSec=4 }
$io = @{ Icount=0; Populated=$true; IoProfile='delay' }
& ./tools/qemu-coldboot.ps1 @boot @io -Pkg $r8 -Work "$runs/r8"
& ./tools/qemu-coldboot.ps1 @boot @io -Pkg $r9 -Work "$runs/r9"
& ./tools/qemu-coldboot.ps1 @boot @io -Pkg $control -Work "$runs/external" -ExpectWorkers 9 -IoBudget '500,3000000,0'
& ./tools/qemu-coldboot.ps1 @boot @io -Pkg $embedded -Work "$runs/embedded" -ExpectWorkers 9 -IoBudget '500,3000000,0'
```

`-Populated` builds a roughly 256 MiB exFAT partition with 3,072 tiny files
in eight DCIM subdirectories. Directory clusters have gaps. File sizes do
not model actual photos. `trace` reports submitted NVMe commands, `delay`
also defers the SQ head on a virtual timer. The shared service schedule uses
80 us plus bytes / 256, a 900 us nonsequential penalty and 0?100 us of
repeatable jitter. These are synthetic parameters. A single active queue
can have zero measured contention, as in the following runs.

| QEMU sample | Active workers | Reads | Read bytes | Writes | Budget verdict |
|---|---:|---:|---:|---:|---|
| r8 | 7 | 334 | 1672704 | 42 | trace only, no limits |
| r9 | 7 | 334 | 1676800 | 42 | trace only, no limits |
| external | 9 | 348 | 1874944 | 34 | fail, font estimate 1124 ms |
| embedded | 9 | 340 | 1841664 | 35 | pass, font estimate 0 ms |

All four reached `phase=4 stage=8 result=0`. Counts include the settle
window and vary with guest activity. The optional third limit uses the
midpoint of the reported camera range (935?1313 ms) per `font_opens`.
External guest `open_ms=1 seek_ms=0` is reported separately in `coldboot.json`.
The estimate does not delay FILESRV. It cannot predict lock fallback, dual
slot configuration, NVM or a warm 64 KiB read. Missing font fields fail the
third limit. Use two limits on older builds. Missing reads, broken sequence
numbers and excess counts fail the probe. Trace counts measure submissions,
not completions. Legacy incident replay measures through shutdown.

## Q2. System reset

```powershell
& ./tools/qemu-coldboot.ps1 @boot -Pkg $r8 -Work "$runs/reset" -Icount 0 -ResetCycles 3 -ExpectWorkers 7
& ./tools/replay-incidents.ps1 -Pkg $r8 -Loader $loader -Work "$runs/replay" -TimeoutSec 60 -ResetCycles 3 -ExpectWorkers 7
& ./tools/qemu-coldboot.ps1 @boot -Pkg $r8 -Work "$runs/body" -Icount 0 -MachineExtra body-resume=on -ExpectWorkers 7
```

The probe sends the MCU power switch off and on via QOM, then QMP
`system_reset`. It opens no GDB port. `reset-domains=on` clears RTOS DRAM,
mailbox, GPIO and core-release state, restores the staged image and SRAM,
retains the body flag and external buffer, and resets the application CPUs.
It is an experimental reset policy. A pass requires confirmed guest shutdown,
a fresh control-page transition and live Port, menu and expected workers in
every cycle. The first failure ends the run. `-WarmCycles` still uses injection.

QEMU reported `Z63_RESET epoch=1 retained=1` and `Z63_RESET cpu0=0x40160000`.
The power-hold shutdown was not observed (`off_status` stayed `running`).
The first reset remained at phase 0 with CPUs 0?2 at `0x40190bd8`.
Replay returned `c3_shutdown_warm FAIL`. Standalone body resume also timed
out at phase 0. MCU power sequencing and the card mount race remain open.

## Q3. Concurrency, boot watchdog and audits

```powershell
& ./tools/qemu-coldboot.ps1 @boot -Pkg $r8 -Work "$runs/mt" -MTTCG -Watchdog 2
& ./tools/qemu-coldboot.ps1 @boot @io -Pkg $r8 -Work "$runs/stacks" -ExpectWorkers 7 -AuditStacks
python -B tools/audit_exec.py $trace $virtualBase $physicalBase $length
```

MTTCG uses `thread=multi` with uneven stop/continue intervals during boot.
It rejects icount. The host watchdog measures unchanged loader control words
in wall seconds until the first ready or failure indication. On timeout it
stops the VM, records registers and bounded DDR x29 chains in `run/watchdog.json`,
issues a reset and fails. Two seconds was a deliberately short timeout. QEMU
reported five CPUs and CPU0 `PC=000000004016d2dc`. No valid frames were
available. The reset encountered `Z63_UNMAPPED write addr=0x000010010`.
The hardware watchdog registers and feed period remain unknown. This test
does not establish a guest deadlock or exercise a hardware watchdog.

The stack probe compares the last guard line and first native stack line
before and after settle using the supported worker metadata. QEMU checked
seven r8 workers. It writes no canary, cannot see damage before the first
sample and does not cover EL0 stacks. A change is an alarm requiring inspection.

The standalone cache audit consumes a single CPU slice of upstream QEMU
`execlog` with `reg=x*`, full store addresses and no instruction filtering.
Supply one executable VA-to-PA linear mapping in bytes, aligned to 64 bytes.
It checks store, DC clean, DSB, IC invalidate, DSB and ISB before re-execution.
Use only complete ordered traces with the same VA for maintenance and fetch.
Mixed CPUs, missing register history while tracking a patch, or no observed
write-to-fetch pair cannot pass. Stores are tracked at their starting line.
This audit has synthetic host tests only. Aliases, cross-line writes and
inter-core ordering require additional instrumentation.

## Q4. Real SAPP with private NOR and NAND

Use a fresh private run directory and the matching C2.01 input copies. Supply
the same loader used for the firmware boot test. The input EG stays read-only.
The probe uses the existing USB/IP client on loopback. It copies the card,
NAND, EG and user NOR into a unique directory before launching QEMU. It
requires the shared lock, successful NVMe reads, both NAND mounts READY
and card state 4. The guest uses the direct C entry and skips PCIe assembly
initialization. The queue accepts 512-byte sectors, page-aligned PRPs and at
most one list page. The separate marker test below exercises a card write and flush.

```powershell
python -B -c "import sys,pathlib; sys.path.insert(0,'z63-tools'); import fenestra_flow as f; f.build_mbr_exfat({'loader.zplugin':pathlib.Path(sys.argv[1]).read_bytes()},pathlib.Path(sys.argv[2]))" $loader "$runs/sapp.raw"
$probe = @('-B','z63-tools/sapp_probe.py','--sapp',$payload,'--snor',$userCopy,'--card',"$runs/sapp.raw",'--seconds','4','--verify-plugin','loader.zplugin','--lock-timeout','480')
python @probe --nand $nandCopy --bios $egCopy --run-dir "$runs/install" --virtual-action install
if ($LASTEXITCODE) { throw 'SAPP install failed' }
$media = (Get-Item "$runs/install/media-*").FullName
& ./tools/qemu-coldboot.ps1 -SappMedia $media -Work "$runs/fw" -Pkg $r8 -Icount 0 -PortV3 -ExpectWorkers 7 -SettleSec 6 -Keep
python @probe --nand "$runs/fw/run/nand.img" --bios "$media/after.rom" --run-dir "$runs/revert" --virtual-action revert --original $egCopy
python @probe --nand $nandCopy --bios $wrongVersionCopy --run-dir "$runs/identity" --check-plugin
```

The virtual action reads the C2.01 whiteboard before sending any mutation.
For this SAPP configuration the NOR controller is limited to a volatile EG
window. It has no host file descriptor for EG. QMP snapshots that window
into the private directory after command completion. A new firmware process
uses the snapshot and a copy of the physical NAND model, omitting the host
installer and `plugin-store`. `-Keep` retains the firmware NAND for the
second SAPP process. The history marker count is a raw byte search including
old pages. The history command, remount and exact EG comparison provide
separate checks. None of these files are for use on physical hardware.

Loader 0.1.6 reported `SAPP CARD_HASH bytes=32408 match=True` and
`SAPP virtual install completion=True`. There were 15 reads and no card
writes. Firmware boot without a synthetic store reported
`phase=4 stage=8 result=0 ready=16.56s worker_count=7` and `Port v3 pass=True`.
A second SAPP process mounted both stores READY, completed history and revert,
and reported `SAPP EG_changed=True NAND_changed=True SAPHIST2=18 restored=True`.
This tests execution after restart. It does not independently prove which
NAND records firmware validated.

The older fixture reported `SAPP CARD_HASH bytes=28240 match=True` and
`SAPP PATCH_CHECK pass=True`. QEMU recorded `Z63_NAND: first PROGRAM (row 0x280)`
and four EG erases with 1024 page programs. NAND history markers increased
from 0 to 10. Its firmware boot reached phase 4 but lacked retained APP_READY
and failed the v3 worker check. A fresh SAPP mounted the firmware NAND and
restored all original EG bytes. The raw NAND retained 18 history markers.

For the identity control, only version strings in a private EG copy were
changed to C2.02. SAPP itself still returned successful PATCH_CHECK. The
probe checks the whiteboard separately and rejects this mismatch. This is
a host guard. It does not establish a rejection by the guest installer.

### Card write control

Build a separate card with a plugin and an inert marker. The test only
accepts these two entries, renames the marker via SAPP in the private copy,
and checks the directory and plugin contents again after QEMU exits.

```powershell
python -B -c "import sys,pathlib; sys.path.insert(0,'z63-tools'); import fenestra_flow as f; f.build_mbr_exfat({'loader.zplugin':pathlib.Path(sys.argv[1]).read_bytes(),'PROBE.BIN':b'virtual card marker'},pathlib.Path(sys.argv[2]))" $loader "$runs/write.raw"
python -B z63-tools/sapp_probe.py --sapp $payload --bios $egCopy --nand $nandCopy --snor $userCopy --card "$runs/write.raw" --run-dir "$runs/write" --verify-plugin loader.zplugin --test-card-write --seconds 4 --lock-timeout 600
```

The first attempt hit the block layer write permission assertion. After
claiming write permission on the virtual backend, QEMU reported
`Z63_SAPP_IO q=1 op=1 lba=511 nlb=1 status=0` followed by a successful flush.
The probe reported `SAPP reads=8 writes=1` and `SAPP marker rename verified=True`.
