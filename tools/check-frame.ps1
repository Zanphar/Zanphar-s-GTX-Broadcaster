<#
.SYNOPSIS
    Frame Server triage: recent service events, the newest 7023 failure, current
    service state, WPR sessions and the capture artifacts on disk.

.DESCRIPTION
    Read-only diagnostic. Run it before and after a capture attempt to see what
    changed. Every step is numbered, commented, and written both to the console
    and to a timestamped log file so a run can be attached to a bug report.

    Steps:
      1  environment (elevation, OS build, WPR availability)
      2  current state of FrameServer and the camera driver services
      3  recent System-log service events (7023/7031/7034/7036/7000/7009)
      4  newest 7023 in full - the Frame Server start failure text
      5  active WPR trace sessions
      6  capture artifacts (tools\frameserver-*.etl) and their sizes

.PARAMETER Minutes
    How far back to look for service events. Default 15.

.PARAMETER LogPath
    Log file to append to. Defaults to check-frame.log next to this script.

.EXAMPLE
    .\check-frame.ps1
    .\check-frame.ps1 -Minutes 60
#>
[CmdletBinding()]
param(
    [int]$Minutes = 15,
    # Resolved below: $PSScriptRoot is not yet populated when parameter
    # defaults are evaluated under -File, so it cannot be used here.
    [string]$LogPath = ''
)

if (-not $LogPath) {
    $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'check-frame.log'
}

# Fail loudly on real mistakes, but never let one unreadable event log abort the
# whole report - each step catches its own errors below.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Continue'

$script:LogFile  = $LogPath
$script:StepNo   = 0
$script:StepMax  = 6
$script:Warnings = 0

function Write-Log {
    <# Timestamped line to console and log file, kept identical in both. #>
    param(
        [string]$Text,
        [ConsoleColor]$Color = 'Gray'
    )
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $Text
    Write-Host $line -ForegroundColor $Color
    try {
        Add-Content -LiteralPath $script:LogFile -Value $line -Encoding utf8
    } catch {
        # A locked or read-only log file must not stop the diagnosis.
    }
}

function Write-Step {
    <# Numbered section header, so the log reads as a checklist. #>
    param([string]$Text)
    $script:StepNo++
    Write-Log ("({0}/{1}) {2}" -f $script:StepNo, $script:StepMax, $Text) 'Cyan'
}

function Write-Warn {
    <# Non-fatal problem worth flagging in the summary. #>
    param([string]$Text)
    $script:Warnings++
    Write-Log ("      WARN: " + $Text) 'Yellow'
}

# Start a fresh log for this run and stamp the invocation.
try { Set-Content -LiteralPath $script:LogFile -Value '' -Encoding utf8 } catch { }
Write-Log '==== check-frame.ps1 ====' 'White'
Write-Log ("invoked  : {0}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Write-Log ("looking back: {0} min" -f $Minutes)

# ---------------------------------------------------------------------------
# 1. Environment
# ---------------------------------------------------------------------------
Write-Step 'environment'
$isAdmin = $false
try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    $isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
} catch {
    Write-Warn "could not read the current identity: $($_.Exception.Message)"
}
Write-Log ("      elevated : {0}" -f $(if ($isAdmin) { 'yes' } else { 'no (captures will refuse to start)' }))

try {
    $os = Get-CimInstance -ClassName Win32_OperatingSystem -ErrorAction Stop
    Write-Log ("      os       : {0} build {1}" -f $os.Caption, $os.BuildNumber)
} catch {
    Write-Warn "could not read the OS version: $($_.Exception.Message)"
}

$wpr = Join-Path $env:SystemRoot 'System32\wpr.exe'
if (Test-Path -LiteralPath $wpr) {
    Write-Log "      wpr.exe  : $wpr"
} else {
    Write-Warn "wpr.exe not found at $wpr"
}

# ---------------------------------------------------------------------------
# 2. Service state
# ---------------------------------------------------------------------------
Write-Step 'service state'
foreach ($name in @('FrameServer', 'SecureUSBVideo')) {
    try {
        $svc = Get-Service -Name $name -ErrorAction Stop
        Write-Log ("      {0,-16} {1}" -f ($name + ':'), $svc.Status)
    } catch {
        # A missing SecureUSBVideo SCM entry is normal on this image (it is a
        # UMDF service registered in the WUDF store, not an SCM service).
        Write-Log ("      {0,-16} not present" -f ($name + ':'))
    }
}

try {
    # The Camera service group runs in a shared svchost; its command line is the
    # only way to tell it apart from the other svchost instances.
    $hosts = @(Get-CimInstance -ClassName Win32_Process -Filter "Name='svchost.exe'" -ErrorAction Stop |
        Where-Object { $_.CommandLine -like '*-k Camera*' })
    if ($hosts.Count -gt 0) {
        foreach ($h in $hosts) {
            Write-Log ("      Camera host      svchost pid {0}" -f $h.ProcessId)
        }
    } else {
        Write-Log '      Camera host      none running'
    }
} catch {
    Write-Warn "could not list svchost instances: $($_.Exception.Message)"
}

# ---------------------------------------------------------------------------
# 3. Recent service events
# ---------------------------------------------------------------------------
Write-Step ("System events from the last {0} min" -f $Minutes)
$since = (Get-Date).AddMinutes(-$Minutes)
$ids = 7023, 7031, 7034, 7036, 7000, 7009
# SilentlyContinue on purpose: an empty window is a normal result, not an error.
$events = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $since } -ErrorAction SilentlyContinue |
    Where-Object { $ids -contains $_.Id } |
    Sort-Object TimeCreated)
if ($events.Count -eq 0 -and -not (Test-Path -LiteralPath 'HKLM:\')) {
    Write-Warn 'System event log unreadable'
}

if (-not $events) {
    Write-Log '      none'
} else {
    foreach ($e in $events) {
        # First non-empty message line is enough to identify the service.
        $first = ($e.Message -split "`r?`n" | Where-Object { $_ -ne '' } | Select-Object -First 1)
        Write-Log ("      {0:HH:mm:ss}  {1}  {2}" -f $e.TimeCreated, $e.Id, $first)
        try { Add-Content -LiteralPath $script:LogFile -Value $first -Encoding utf8 } catch { }
    }
}

# ---------------------------------------------------------------------------
# 4. Newest 7023 in full
# ---------------------------------------------------------------------------
Write-Step 'newest 7023 (Frame Server start failure)'
$last = Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 7023 } -MaxEvents 1 -ErrorAction SilentlyContinue
if ($null -ne $last) {
    Write-Log ("      at {0:yyyy-MM-dd HH:mm:ss}" -f $last.TimeCreated)
    foreach ($line in ($last.Message -split "`r?`n" | Where-Object { $_ -ne '' })) {
        Write-Log ("      " + $line)
    }
} else {
    Write-Log '      no 7023 event found'
}

# ---------------------------------------------------------------------------
# 5. Active WPR sessions - a leftover session blocks the next capture.
# ---------------------------------------------------------------------------
Write-Step 'active WPR sessions'
try {
    $status = & $wpr -status 2>&1 | Out-String
    $status = $status.Trim()
    if ($status) {
        foreach ($line in ($status -split "`r?`n")) {
            Write-Log ("      " + $line.TrimEnd())
        }
    } else {
        Write-Log '      no session'
    }
} catch {
    Write-Warn "wpr -status failed: $($_.Exception.Message)"
}

# ---------------------------------------------------------------------------
# 6. Capture artifacts
# ---------------------------------------------------------------------------
Write-Step 'capture artifacts'
$etls = @(Get-ChildItem -LiteralPath $PSScriptRoot -Filter 'frameserver-*.etl' -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime)
if (-not $etls) {
    Write-Log '      none - run wpr-capture.cmd camera|service (elevated)'
} else {
    foreach ($f in $etls) {
        Write-Log ("      {0,-32} {1,10:N0} bytes  {2:yyyy-MM-dd HH:mm}" -f $f.Name, $f.Length, $f.LastWriteTime)
    }
}

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
Write-Log '' 
$summary = if ($script:Warnings -eq 0) {
    'done - no warnings'
} else {
    "done - $($script:Warnings) warning(s), see WARN lines above"
}
Write-Log $summary 'White'
Write-Log ("log file : {0}" -f $script:LogFile)
