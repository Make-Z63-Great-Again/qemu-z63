<#
.SYNOPSIS
One QEMU cold boot of a Fenestra Z6III card package; exit 0 = pass.
.DESCRIPTION
Builds a private virtual exFAT card from <Pkg>\FENESTRA, boots it once in the
Z6III QEMU model (serialized by FENESTRA_QEMU_LOCK) and prints
phase/stage/result/ready plus whatever the guest wrote back to the card
(BOOTDIAG.TXT, LOADTIME.TXT, GATE.CFG). Never touches a physical card or
physical drive, Flash, NOR, NAND or NVM: the card is a file under <Work>.
-PortV3 checks startup, menu and workers. -WarmCycles uses the matching
-PortElf to inject shutdown and wake, optionally during the first load.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Pkg,
    [string]$Work = (Join-Path $env:TEMP ('z63-coldboot-' + [IO.Path]::GetFileName(([IO.Path]::GetFullPath($Pkg).TrimEnd('\'))))),
    [int]$TimeoutSec = 90,
    [ValidateSet('', 'all-off-cold', 'all-on-cold', 'module-fault-recovery')]
    [string]$Scenario = '',
    [string]$Loader = '',
    [switch]$PortV3,
    [ValidateRange(0,10)][int]$WarmCycles = 0,
    [string]$PortElf = '',
    [switch]$ShutdownDuringLoad,
    [switch]$InjectAppReady,
    [ValidateSet('', '0', '1')]
    [string]$Master = '',
    [ValidateSet('exfat', 'fat32')]
    [string]$Fs = 'exfat',
    [string]$MachineExtra = '',
    [int]$ExpectWorkers = -1,
    [double]$SettleSec = 0,
    [int]$Icount = -1,
    [ValidateRange(0,10)][int]$ResetCycles = 0,
    [switch]$MTTCG,
    [switch]$AuditStacks,
    [string]$SappMedia,
    [double]$Watchdog,
    [switch]$Populated,
    [ValidateSet('trace', 'delay')][string]$IoProfile,
    [string]$IoBudget,
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
$Python = if ($env:FENESTRA_PYTHON) { $env:FENESTRA_PYTHON } else { (Get-Command python -ErrorAction SilentlyContinue).Source }
if (-not $Python) { throw "python not found, set FENESTRA_PYTHON" }
$LockPath = if ($env:FENESTRA_QEMU_LOCK) { $env:FENESTRA_QEMU_LOCK } else { Join-Path $env:TEMP 'qemu-z63.lock' }

foreach ($path in @($Pkg, $Work, $Loader, $PortElf, $SappMedia)) {
    if ($path -and [IO.Path]::GetFullPath($path) -match '^(?:[Ee]:|\\)') { throw "Refusing path $path" }
}
$PkgFull = [IO.Path]::GetFullPath($Pkg)
if (-not (Test-Path -LiteralPath (Join-Path $PkgFull 'FENESTRA\BOOT.BIN') -PathType Leaf)) {
    throw "package missing FENESTRA\BOOT.BIN: $PkgFull"
}
if (-not (Test-Path -LiteralPath $Python -PathType Leaf)) { throw "missing python: $Python" }
New-Item -ItemType Directory -Path $Work -Force | Out-Null
$WorkFull = [IO.Path]::GetFullPath($Work)

# Exclusive QEMU: CreateNew is atomic, so concurrent scripts cannot both boot.
$token = "qemu-coldboot pid=$PID at=$(Get-Date -Format o)"
$waited = 0
while ($true) {
    try {
        $stream = [IO.File]::Open($LockPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
        try {
            $bytes = [Text.Encoding]::UTF8.GetBytes($token + " pkg=" + $PkgFull + "`n")
            $stream.Write($bytes, 0, $bytes.Length)
        } finally { $stream.Dispose() }
        break
    } catch [System.IO.IOException] {
        if ($waited -ge 1800) { throw "qemu.lock busy for ${waited}s: $LockPath" }
        Start-Sleep -Milliseconds 300
        $waited += 0.3
    }
}

$code = 1
try {
    $pyArgs = @('-B', (Join-Path $PSScriptRoot 'qemu-coldboot.py'), '--pkg', $PkgFull,
        '--work', $WorkFull, '--timeout', [string]$TimeoutSec, '--fs', $Fs)
    if ($ResetCycles) { $pyArgs += @('--reset-cycles', [string]$ResetCycles) }
    if ($MTTCG) { $pyArgs += '--mttcg' }
    if ($SappMedia) { $pyArgs += @('--sapp-media', [IO.Path]::GetFullPath($SappMedia)) }
    if ($AuditStacks) { $pyArgs += '--audit-stacks' }
    if ($Watchdog) { $pyArgs += @('--watchdog', [string]$Watchdog) }
    if ($Populated) { $pyArgs += '--populated' }
    if ($IoProfile) { $pyArgs += @('--io-profile', $IoProfile) }
    if ($IoBudget) { $pyArgs += @('--io-budget', $IoBudget) }
    if ($Scenario) { $pyArgs += @('--scenario', $Scenario) }
    if ($Loader) { $pyArgs += @('--loader', [IO.Path]::GetFullPath($Loader)) }
    if ($PortV3) { $pyArgs += '--port-v3' }
    if ($WarmCycles) { $pyArgs += @('--warm-cycles', [string]$WarmCycles) }
    if ($PortElf) { $pyArgs += @('--port-elf', [IO.Path]::GetFullPath($PortElf)) }
    if ($ShutdownDuringLoad) { $pyArgs += '--shutdown-during-load' }
    if ($InjectAppReady) { $pyArgs += '--inject-app-ready' }
    if ($MachineExtra) { $pyArgs += @('--machine-extra', $MachineExtra) }
    if ($ExpectWorkers -ge 0) { $pyArgs += @('--expect-workers', [string]$ExpectWorkers) }
    if ($SettleSec -gt 0) { $pyArgs += @('--settle', [string]$SettleSec) }
    # shift=0 is the deterministic virtual clock: without it a busy host
    # stretches the 10 s card-mount window and reports a false phase=2.
    if ($Icount -ge 0) { $pyArgs += @('--icount', [string]$Icount) }
    if ($Master -ne '') {
        if (-not $InjectAppReady) { throw '-Master requires -InjectAppReady' }
        $pyArgs += @('--master', $Master)
    }
    $json = & $Python @pyArgs
    $code = $LASTEXITCODE
    if (-not $json) { throw "Cold boot did not produce a result (exit $code)" }
    $s = ($json -join "`n") | ConvertFrom-Json
    if ($InjectAppReady) {
        Write-Host ("inject: step={0} app_ready_ok={1} idle_attempts={2} detached={3} error={4}" -f `
            $s.inject.step, $s.inject.app_ready.ok, $s.inject.idle_attempts, $s.inject.detached, $s.inject.error)
        if ($null -ne $s.inject.master_on_before) {
            Write-Host ("APP_READY: master_on {0} -> {1}, menu={2}" -f `
                $s.inject.master_on_before, $s.inject.master_on_after, $s.inject.menu_after)
        }
        if ($s.inject.set_master) {
            # Z63_GATE_OK=0, ERR_INVALID=-1, ERR_STATE=-2, ERR_STORE=-3 (z63_extension_gate.h)
            Write-Host ("set_master({0}): x0={1} save_diag step={2} rc={3} bytes={4} master_on={5}" -f `
                $Master, $s.inject.set_master.x0, $s.inject.save_diag.step, $s.inject.save_diag.rc,
                $s.inject.save_diag.bytes, $s.inject.master_on_final)
        }
        if ($s.gate_cfg) {
            Write-Host ("GATE.CFG on card: " + $s.gate_cfg)
        }
        Write-Host ("APP_READY state: app_ready={0} claimed={1} startup_phase={2} menu={3}" -f `
            $s.app_ready, $s.app_ready_claimed, $s.startup_phase, $s.menu)
    }
    # Only the fault-recovery scenario is expected to boot without module workers.
    if ($code -eq 0 -and $Scenario -ne 'module-fault-recovery' -and -not ($s.worker_count -gt 0)) { $code = 1 }
    if ($code -eq 0 -and $ExpectWorkers -ge 0 -and $s.worker_count -ne $ExpectWorkers) { $code = 1 }
    $bootdiag = if ($s.bootdiag) { ($s.bootdiag -replace "`n", ' | ').Trim(' |') } else { 'NOT WRITTEN' }
    Write-Host ("pkg={0} scenario={1} fs={2} icount={3}" -f $PkgFull, $s.scenario, $s.fs, $s.icount)
    if ($s.exceptions -gt 0) {
        foreach ($ex in $s.serial_faults.items) {
            Write-Host ("guest exception: EC={0} ESR={1} FAR={2} X24={3} PC={4} task={5} fault29={6}" -f `
                $ex.ec, $ex.esr, $ex.far, $ex.x24, $ex.pc, $ex.task, $ex.fault29_signature)
        }
    }
    $ready = if ($null -ne $s.ready) { "$($s.ready)s" } else { 'not-sampled' }
    Write-Host ("phase={0} stage={1} result={2} ready={3} worker_count={4}" -f `
        $s.phase, $s.stage, $s.result, $ready, $s.worker_count)
    if ($null -ne $s.journal_status) { Write-Host "journal=$($s.journal_status)" }
    Write-Host ("BOOTDIAG: " + $bootdiag)
    if ($s.port_v3) {
        Write-Host ("Port v3 pass={0} error={1}" -f $s.port_v3.pass, $s.port_v3.error)
        foreach ($failure in $s.port_v3.bootrec_errors) { Write-Host "BOOTREC: $failure" }
        foreach ($cycle in $s.port_v3.cycles) {
            Write-Host ("injected shutdown/wake armed={0} warm_count={1} menu={2} modules={3}" -f $cycle.off.armed, $cycle.resumed.warm_count, $cycle.resumed.menu_attached, $cycle.resumed.modules)
        }
    }
    if ($s.io) { Write-Host ("IO " + ($s.io | ConvertTo-Json -Compress)) }
    if ($s.loadtime) { Write-Host ("LOADTIME: " + (($s.loadtime -replace "`n", ' | ').Trim(' |'))) }
    Write-Host ("details: " + (Join-Path $WorkFull 'coldboot.json'))
    if ($code -ne 0) { Write-Host ("FAIL drive={0} gate={1} diag={2}" -f $s.drive, $s.gate, ($s.diag -join ',')) }
} finally {
    try {
        if ((Test-Path -LiteralPath $LockPath -PathType Leaf) -and
            ((Get-Content -LiteralPath $LockPath -Raw) -and (Get-Content -LiteralPath $LockPath -Raw).Contains($token))) {
            Remove-Item -LiteralPath $LockPath -Force
        }
    } catch {}
}
if (-not $Keep) {
    foreach ($rel in @('card.raw', 'card.part.img', 'eg.installed.bin', 'plugin-store.bin', 'run\snor.bin', 'run\nand.img')) {
        $f = Join-Path $WorkFull $rel
        if (Test-Path -LiteralPath $f -PathType Leaf) { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
    }
}
exit $code
