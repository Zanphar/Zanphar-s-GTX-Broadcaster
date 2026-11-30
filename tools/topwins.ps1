<#
.SYNOPSIS
    List the titles of all visible top-level windows.

.DESCRIPTION
    The broadest window listing in the toolbox: every visible top-level window
    that has a title, in enumeration order. When the Camera app is up but the
    narrower filters find nothing, this shows what the shell actually created.

    Steps:
      1  load the EnumWindows helper
      2  collect the visible titles
      3  print them

.PARAMETER LogPath
    Log file; defaults to topwins.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\topwins.ps1
#>
[CmdletBinding()]
param(
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
topwins.ps1 - titles of all visible top-level windows

  -LogPath <file>   log file (default: topwins.log next to this script)
  -Help             this text

Read-only.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'topwins.log' }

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
Write-Log '==== topwins.ps1 ====' 'White'

# ---------------------------------------------------------------------------
# 1. EnumWindows callback needs a compiled helper; the delegate cannot be
#    declared in pure PowerShell.
# ---------------------------------------------------------------------------
Write-Step 'loading the window enumerator'
Add-Type -Namespace TWin -Name W -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumWin cb, System.IntPtr l);
public delegate bool EnumWin(System.IntPtr h, System.IntPtr l);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(System.IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
'@

# ---------------------------------------------------------------------------
# 2. Collect. Titles live in a script-scoped list because the callback runs
#    outside the pipeline.
# ---------------------------------------------------------------------------
Write-Step 'collecting visible titles'
$script:titles = @()
$cb = {
    param($h, $l)
    if ([TWin.W]::IsWindowVisible($h)) {
        $sb = New-Object Text.StringBuilder 256
        [TWin.W]::GetWindowText($h, $sb, 256) | Out-Null
        $t = $sb.ToString()
        if ($t -ne '') { $script:titles += "WIN: $t" }
    }
    return $true
}
[TWin.W]::EnumWindows($cb, [System.IntPtr]::Zero) | Out-Null

# ---------------------------------------------------------------------------
# 3. Print, numbered so a window can be referred to in later notes.
# ---------------------------------------------------------------------------
Write-Step 'printing titles'
if ($script:titles.Count -eq 0) {
    Write-Log '      no visible titled windows'
} else {
    $i = 0
    foreach ($t in $script:titles) {
        $i++
        Write-Log ("      {0,3}. {1}" -f $i, ($t -replace '^WIN: ', ''))
    }
}
Write-Log ("      {0} window(s)" -f $script:titles.Count)
Write-Log 'done'
