<#
.SYNOPSIS
    List the visible windows that belong to the camera UI stack.

.DESCRIPTION
    Filtered window listing: the Camera app itself, the shell hosts that draw
    its window, and anything whose title mentions "Camera". Useful when the app
    appears to be running but no window (or a dead window) is on screen.

    Steps:
      1  load the visible-window enumerator
      2  snapshot the process names by pid
      3  print the matching rows (pid, process, class, title)

.PARAMETER LogPath
    Log file; defaults to list-camera-windows.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\list-camera-windows.ps1
#>
[CmdletBinding()]
param(
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
list-camera-windows.ps1 - visible windows belonging to the camera UI stack

  -LogPath <file>   log file (default: list-camera-windows.log next to this script)
  -Help             this text

Matches the Camera app, the shell hosts (ApplicationFrameHost,
ShellExperienceHost, explorer) and any title containing "Camera".
Read-only.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'list-camera-windows.log' }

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
Write-Log '==== list-camera-windows.ps1 ====' 'White'

# ---------------------------------------------------------------------------
# 1. Enumerator. Returns "pid|class|title" for every visible titled window, so
#    the filtering can happen in PowerShell.
# ---------------------------------------------------------------------------
Write-Step 'loading the visible-window enumerator'
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public class WinEnum {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    public static List<string> Visible() {
        var rows = new List<string>();
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            uint pid; GetWindowThreadProcessId(h, out pid);
            var t = new StringBuilder(512); GetWindowTextW(h, t, 512);
            var c = new StringBuilder(256); GetClassNameW(h, c, 256);
            string title = t.ToString();
            if (title.Length == 0) return true;
            rows.Add(pid + "|" + c.ToString() + "|" + title);
            return true;
        }, IntPtr.Zero);
        return rows;
    }
}
"@

# ---------------------------------------------------------------------------
# 2. pid -> process name, so a row is readable without a separate lookup.
# ---------------------------------------------------------------------------
Write-Step 'snapshotting process names'
$names = @{}
foreach ($p in Get-Process) { $names[$p.Id] = $p.ProcessName }
Write-Log ("      {0} processes" -f $names.Count)

# ---------------------------------------------------------------------------
# 3. Rows that belong to the camera UI stack.
# ---------------------------------------------------------------------------
Write-Step 'listing matching windows'
$shown = 0
foreach ($row in [WinEnum]::Visible()) {
    $parts = $row.Split('|', 3)
    $winPid = [int]$parts[0]
    $proc = if ($names.ContainsKey($winPid)) { $names[$winPid] } else { '?' }
    if ($proc -match 'Camera|ApplicationFrameHost|ShellExperience|explorer' -or $parts[2] -match 'amera') {
        Write-Log ("      {0,-8} {1,-24} {2,-28} {3}" -f $winPid, $proc, $parts[1], $parts[2])
        $shown++
    }
}
if ($shown -eq 0) {
    Write-Log '      no matching windows - the camera UI is not on screen'
}
Write-Log ("      {0} matching window(s)" -f $shown)
Write-Log 'done'
