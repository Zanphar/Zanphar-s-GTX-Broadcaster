<#
.SYNOPSIS
    Find which processes have a given module loaded.

.DESCRIPTION
    Used to answer "which process is holding the camera DLL" when a rebuild or
    a replace of a capture DLL fails because the file is locked. Every process
    is inspected; a process that cannot be opened (protected, or a different
    integrity level) is skipped rather than failing the scan.

    Steps:
      1  enumerate running processes
      2  inspect each process's loaded modules for the module name
      3  print the holders, then a scan summary

.PARAMETER Name
    Module file name to look for. Default 'ZanpharVcam.dll'.

.PARAMETER LogPath
    Log file; defaults to findlock.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\findlock.ps1
    .\findlock.ps1 -Name ZanpharVcam.dll
#>
[CmdletBinding()]
param(
    [string]$Name = 'ZanpharVcam.dll',
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
findlock.ps1 - which process has a module loaded

  -Name <file.dll>  module file name to look for (default: ZanpharVcam.dll)
  -LogPath <file>   log file (default: findlock.log next to this script)
  -Help             this text

Read-only. Processes that cannot be opened are skipped silently.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'findlock.log' }

$script:LogFile = $LogPath
$script:StepNo  = 0
$script:StepMax = 3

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
Write-Log '==== findlock.ps1 ====' 'White'
Write-Log ("module: {0}" -f $Name)

# ---------------------------------------------------------------------------
# 1. Process list. Get-Process itself can fail on odd entries, so it is guarded.
# ---------------------------------------------------------------------------
Write-Step 'enumerating processes'
$procs = @(Get-Process -ErrorAction SilentlyContinue)
Write-Log ("      {0} processes" -f $procs.Count)

# ---------------------------------------------------------------------------
# 2. Module scan. Accessing .Modules of another user's or a protected process
#    throws; that is expected and each process is isolated in its own try.
# ---------------------------------------------------------------------------
Write-Step 'inspecting loaded modules'
$holders = 0
foreach ($p in $procs) {
    try {
        foreach ($m in $p.Modules) {
            if ($m.FileName -like "*$Name") {
                Write-Log ("      LOCKED BY: {0} PID={1}" -f $p.ProcessName, $p.Id)
                Write-Log ("                  {0}" -f $m.FileName)
                $holders++
                break
            }
        }
    } catch {
        # Protected process or access denied - nothing to report for it.
    }
}

# ---------------------------------------------------------------------------
# 3. Summary. Zero holders means the DLL is free to replace.
# ---------------------------------------------------------------------------
Write-Step 'summary'
if ($holders -eq 0) {
    Write-Log '      no process has it loaded - the file is free to replace'
} else {
    Write-Log ("      {0} process(es) hold it" -f $holders)
}
Write-Log 'done'
