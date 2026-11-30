<#
.SYNOPSIS
    Recent Application-log errors (level 2), newest first.

.DESCRIPTION
    The camera app and the frame server report their failures here as
    Application Errors (0xc000027b, crashes in WindowsCamera.exe, MFCaptureEngine
    faults). This is the quick way to see whether anything faulted, and when.

    Steps:
      1  read up to -MaxEvents level-2 Application events
      2  print time, provider and event id per line

.PARAMETER MaxEvents
    How many of the newest errors to print. Default 15.

.PARAMETER LogPath
    Log file; defaults to evlog.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\evlog.ps1
    .\evlog.ps1 -MaxEvents 40
#>
[CmdletBinding()]
param(
    [int]$MaxEvents = 15,
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
evlog.ps1 - recent Application-log errors

  -MaxEvents <n>    how many of the newest errors to show (default: 15)
  -LogPath <file>   log file (default: evlog.log next to this script)
  -Help             this text

Read-only.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'evlog.log' }

$script:LogFile = $LogPath
$script:StepNo  = 0
$script:StepMax = 2

function Write-Log {
    param([string]$Text, [ConsoleColor]$Color = 'Gray')
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $Text
    Write-Host $line -ForegroundColor $Color
    try { Add-Content -LiteralPath $script:LogFile -Value $line -Encoding utf8 } catch { }
}

function Write-Step {
    param([string]$Text)
    $script:StepNo++
    Write-Log ("({0}/{1}) {2}" -f $script:StepNo, $script:StepMax, $Text) 'Cyan'
}

try { Set-Content -LiteralPath $script:LogFile -Value '' -Encoding utf8 } catch { }
Write-Log '==== evlog.ps1 ====' 'White'

# ---------------------------------------------------------------------------
# 1. Read the events. SilentlyContinue: an empty Application log is a valid
#    answer, and a level filter that matches nothing must not abort the run.
# ---------------------------------------------------------------------------
Write-Step ("reading up to {0} level-2 Application events" -f $MaxEvents)
$events = @(Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Level = 2 } -MaxEvents $MaxEvents -ErrorAction SilentlyContinue)
if ($events.Count -eq 0) {
    Write-Log '      no errors in the Application log'
    Write-Log 'done'
    exit 0
}

# ---------------------------------------------------------------------------
# 2. One line per event: time, provider, id. The full message is in Event
#    Viewer; this is the index.
# ---------------------------------------------------------------------------
Write-Step 'printing the events'
foreach ($e in $events) {
    Write-Log ("      {0:yyyy-MM-dd HH:mm:ss}  {1,-32} {2}" -f $e.TimeCreated, $e.ProviderName, $e.Id)
}
Write-Log ("      {0} event(s)" -f $events.Count)
Write-Log 'done'
