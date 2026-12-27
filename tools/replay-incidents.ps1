<#
.SYNOPSIS
Real-camera incident replay on one Fenestra Z6III card package; exit 0 = pass.
.DESCRIPTION
Boots <Pkg> once in the Z6III QEMU model under the camera's own boot timing
(nothing ready until the SET-UP menu opens, ar_src=3) and replays the
incidents that already happened on the real camera: boot timing, missing
plugins, the 4 MiB plugin heap, whether a menu click reaches the camera-side
hook word, shutdown page restore, card file naming. What the model cannot
reproduce (card speed, warm reboot) is listed with the real-camera field
that stands in for it. Needs the Port's port.elf (FENESTRA_PORT_ELF or
port\port.elf beside the package) and its struct layout
(tools\port_offs.py --src <M6GA-Fenestra tree> --out offs.json).
-Full adds the red/green pairs: the same checks must go red on a package
with the bug and green on the fixed one. Only the virtual card under <Work>
is written; never a physical card, Flash, NOR, NAND or NVM.
.PARAMETER Red
With -Full: a directory of red sample packages (each with FENESTRA\BOOT.BIN).
.PARAMETER Green
With -Full: the fixed package each red sample is compared with.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Pkg,
    [string]$Offs = $(if ($env:FENESTRA_PORT_OFFS) { $env:FENESTRA_PORT_OFFS } else { '' }),
    [string]$Work = (Join-Path $env:TEMP ('z63-replay-' + [IO.Path]::GetFileName(([IO.Path]::GetFullPath($Pkg).TrimEnd('\'))))),
    [int]$TimeoutSec = 120,
    [string]$Mode = 'default',
    [ValidateRange(0,10)][int]$ResetCycles = 0,
    [int]$ExpectWorkers,
    [string]$Loader,
    [switch]$MTTCG,
    [double]$Watchdog,
    [switch]$Populated,
    [ValidateSet('trace', 'delay')][string]$IoProfile,
    [string]$IoBudget,
    [string]$CardThrottle = '',
    [switch]$Full,
    [string]$Red = '',
    [string]$Green = '',
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
if ($ResetCycles -and ($Full -or $CardThrottle)) { throw 'Run reset cycles separately from Full or CardThrottle' }
foreach ($path in @($Pkg, $Work, $Loader, $Offs, $Red, $Green)) {
    if ($path -and [IO.Path]::GetFullPath($path) -match '^(?:[Ee]:|\\)') { throw 'Expected a local path' }
}
$Python = if ($env:FENESTRA_PYTHON) { $env:FENESTRA_PYTHON } else { (Get-Command python -ErrorAction SilentlyContinue).Source }
if (-not $Python) { throw "python not found, set FENESTRA_PYTHON" }
if (-not $Offs -and -not $ResetCycles) { throw "port layout JSON required: -Offs <offs.json> (tools\port_offs.py) or FENESTRA_PORT_OFFS" }
$LockPath = if ($env:FENESTRA_QEMU_LOCK) { $env:FENESTRA_QEMU_LOCK } else { Join-Path $env:TEMP 'qemu-z63.lock' }

function Assert-Pkg([string]$p) {
    $full = [IO.Path]::GetFullPath($p)
    if ($full -match '^[Ee]:') { throw "Refusing drive E: $full" }
    if (-not (Test-Path -LiteralPath (Join-Path $full 'FENESTRA\BOOT.BIN') -PathType Leaf)) {
        throw "package missing FENESTRA\BOOT.BIN: $full"
    }
    return $full
}

function Enter-Lock([string]$why) {
    $token = "qemu-replay pid=$PID at=$(Get-Date -Format o)"
    $waited = 0
    while ($true) {
        try {
            $stream = [IO.File]::Open($LockPath, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read)
            try {
                $bytes = [Text.Encoding]::UTF8.GetBytes($token + " $why`n")
                $stream.Write($bytes, 0, $bytes.Length)
            } finally { $stream.Dispose() }
            return $token
        } catch [System.IO.IOException] {
            if ($waited -ge 1800) { throw "qemu.lock busy for ${waited}s: $LockPath" }
            # Several sessions share this lock and poll it; a short poll is the
            # only way not to lose every race to a 2 s poller.
            Start-Sleep -Milliseconds 300
            $waited += 0.3
        }
    }
}

function Leave-Lock([string]$token) {
    try {
        if ((Test-Path -LiteralPath $LockPath -PathType Leaf) -and
            ((Get-Content -LiteralPath $LockPath -Raw) -and (Get-Content -LiteralPath $LockPath -Raw).Contains($token))) {
            Remove-Item -LiteralPath $LockPath -Force
        }
    } catch {}
}

# One boot under the global QEMU lock; returns the replay JSON.
function Invoke-Replay([string]$pkg, [string]$work, [string]$mode) {
    $null = Assert-Pkg $pkg
    New-Item -ItemType Directory -Path $work -Force | Out-Null
    $pyArgs = @('-B', (Join-Path $PSScriptRoot 'replay_incidents.py'), '--pkg', $pkg, '--work', $work,
        '--timeout', [string]$TimeoutSec, '--mode', $mode)
    if ($Offs) { $pyArgs += @('--offs', $Offs) }
    if ($Loader) { $pyArgs += @('--loader', $Loader) }
    if ($ResetCycles) { $pyArgs += @('--reset-cycles', [string]$ResetCycles, '--expect-workers', [string]$ExpectWorkers) }
    if ($MTTCG) { $pyArgs += '--mttcg' }
    if ($Watchdog) { $pyArgs += @('--watchdog', [string]$Watchdog) }
    if ($Populated) { $pyArgs += '--populated' }
    if ($IoProfile) { $pyArgs += @('--io-profile', $IoProfile) }
    if ($IoBudget) { $pyArgs += @('--io-budget', $IoBudget) }
    if ($CardThrottle) { $pyArgs += @('--card-throttle', $CardThrottle) }
    $token = Enter-Lock $pkg
    try {
        # Native stderr must stay data here: the replay prints its JSON on
        # stdout and a nonzero exit is a verdict, not a PowerShell error.
        $old = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try { $json = & $Python @pyArgs 2>&1 } finally { $ErrorActionPreference = $old }
        $null = $LASTEXITCODE  # the replay verdict is read from the JSON, not the exit code
        $text = (($json | ForEach-Object { "$_" }) -join "`n")
        $i = $text.IndexOf("{")
        if ($i -lt 0) { return @{ verdict = 'ERROR'; error = $text } }
        return ($text.Substring($i) | ConvertFrom-Json)
    } finally {
        Leave-Lock $token
        if (-not $Keep) {
            foreach ($rel in @('card.raw', 'eg.installed.bin', 'plugin-store.bin', 'run\snor.bin', 'run\nand.img')) {
                $f = Join-Path $work $rel
                if (Test-Path -LiteralPath $f -PathType Leaf) { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
            }
        }
    }
}

$PkgFull = Assert-Pkg $Pkg
$WorkFull = [IO.Path]::GetFullPath($Work)
$code = 1
$rows = @()
try {
    $rep = Invoke-Replay $PkgFull $WorkFull $Mode
    if ($rep.verdict -eq 'ERROR') { throw "replay failed: $($rep.error)" }
    $rows += [pscustomobject]@{ Sample = 'pkg'; Verdict = $rep.verdict; Path = $PkgFull }
    foreach ($c in $rep.checks.PSObject.Properties) {
        $rows += [pscustomobject]@{ Sample = '  ' + $c.Name; Verdict = $(if ($c.Value.pass -eq $null) { 'N/A' } elseif ($c.Value.pass) { 'PASS' } else { 'FAIL' }); Path = '' }
    }
    $code = if ($rep.verdict -eq 'PASS') { 0 } else { 1 }
    if ($Full) {
        if (-not $Red -or -not $Green) { throw '-Full needs -Red <dir of red packages> and -Green <fixed package>' }
        # Let other sessions in between samples: never hold the lock across
        # several boots, and leave a gap before queueing again.
        Start-Sleep -Seconds 60
        $greenFull = Assert-Pkg $Green
        # The package just booted is already the fixed one; reuse its result.
        $green = if ($greenFull -eq $PkgFull -and $Mode -eq 'default') { $rep }
                 else { Invoke-Replay $greenFull (Join-Path $WorkFull 'green') 'default' }
        $greenOk = @{}
        foreach ($c in $green.checks.PSObject.Properties) { $greenOk[$c.Name] = [bool]$c.Value.pass }
        $rows += [pscustomobject]@{ Sample = 'green'; Verdict = $green.verdict; Path = $greenFull }
        # A red package is named red-<check>-<what>; only that check has to be
        # red on it and green on the fixed package.
        foreach ($d in Get-ChildItem -LiteralPath $Red -Directory | Sort-Object Name) {
            if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'FENESTRA\BOOT.BIN'))) { continue }
            if ($d.Name -notmatch '^red-(c\d)[-_]') { continue }
            $check = $Matches[1]
            $name = $d.Name
            $mode = if ($name -like '*-inject') { 'inject' } else { 'default' }
            $red = Invoke-Replay $d.FullName (Join-Path $WorkFull ('red-' + $name)) $mode
            $entry = $red.checks.PSObject.Properties | Where-Object { $_.Name -like "$check`_*" } | Select-Object -First 1
            $isRed = $entry -and -not [bool]$entry.Value.pass
            $pair = if ($isRed -and $greenOk[$entry.Name]) { 'red/green OK' }
                    elseif ($isRed) { "BOTH RED ($($entry.Name))" }
                    elseif ($entry) { "NOT RED ($($entry.Name))" }
                    else { "check $check missing" }
            if ($pair -ne 'red/green OK') { $code = 1 }
            $rows += [pscustomobject]@{ Sample = $name; Verdict = $pair; Path = $entry.Name }
            Start-Sleep -Seconds 60
        }
    }
} finally {
    $rows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
    $rows | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $WorkFull 'replay-summary.json') -Encoding UTF8
}
exit $code
