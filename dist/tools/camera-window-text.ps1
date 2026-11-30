<#
.SYNOPSIS
    Dump the UI Automation tree of the Windows Camera app window by title.

.DESCRIPTION
    Same idea as camera-ui-dump.ps1, but it finds the window by title instead
    of by process, which also works for the shell-hosted (ApplicationFrameWindow)
    presentation of the app.

    Steps:
      1  load UIAutomation and the window-lookup helper
      2  find the visible top-level window whose title contains -Title
      3  attach a UIA element to it
      4  walk the tree, printing named controls (an error string shows up here)

.PARAMETER Title
    Title fragment to look for. Default 'Camera'.

.PARAMETER LogPath
    Log file; defaults to camera-window-text.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\camera-window-text.ps1
    .\camera-window-text.ps1 -Title 'Camera' -LogPath $env:TEMP\cam.txt
#>
[CmdletBinding()]
param(
    [string]$Title = 'Camera',
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
camera-window-text.ps1 - UIA text of the Camera app window, found by title

  -Title <text>     title fragment to match (default: Camera)
  -LogPath <file>   log file (default: camera-window-text.log next to this script)
  -Help             this text

Read-only. Run it while the Camera app is on screen; a hung app still exposes
its window, which is exactly what this dumps.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'camera-window-text.log' }

$script:LogFile = $LogPath
$script:StepNo  = 0
$script:StepMax = 4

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
Write-Log '==== camera-window-text.ps1 ====' 'White'
Write-Log ("looking for title containing: {0}" -f $Title)

# ---------------------------------------------------------------------------
# 1. UIAutomation + the lookup helper (title and class are not readable from
#    PowerShell without these P/Invokes).
# ---------------------------------------------------------------------------
Write-Step 'loading UIAutomation and the window-lookup helper'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public class FindCam {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    public static IntPtr Find(string titlePart) {
        IntPtr result = IntPtr.Zero;
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            var t = new StringBuilder(512); GetWindowTextW(h, t, 512);
            var c = new StringBuilder(256); GetClassNameW(h, c, 256);
            if (t.ToString().IndexOf(titlePart, StringComparison.OrdinalIgnoreCase) >= 0 &&
                c.ToString().Contains("ApplicationFrameWindow")) {
                result = h; return false;
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }
}
"@

# ---------------------------------------------------------------------------
# 2. Find the window. Only visible ApplicationFrameWindow hosts are matched,
#    because that is how the shipped Camera app is presented.
# ---------------------------------------------------------------------------
Write-Step 'locating the window'
$hwnd = [FindCam]::Find($Title)
if ($hwnd -eq [IntPtr]::Zero) {
    Write-Log '      Camera window not found - is the app open?'
    Write-Log 'done'
    exit 0
}
Write-Log ("      hwnd: {0}" -f $hwnd)

# ---------------------------------------------------------------------------
# 3. Attach a UIA element to that hwnd.
# ---------------------------------------------------------------------------
Write-Step 'attaching a UI Automation element'
$win = [System.Windows.Automation.AutomationElement]::FromHandle($hwnd)
if ($null -eq $win) {
    Write-Log '      UIA element unavailable for this window'
    Write-Log 'done'
    exit 0
}
Write-Log ("      UIA name: {0}" -f $win.Current.Name)

# ---------------------------------------------------------------------------
# 4. Walk the tree. Depth 16 is deeper than camera-ui-dump because the shell
#    host adds a couple of layers above the app content.
# ---------------------------------------------------------------------------
Write-Step 'walking the UI Automation tree'
$walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker

function Dump-Tree {
    param($Element, [int]$Depth)
    if ($Depth -gt 16) { return }
    $name = $Element.Current.Name
    $type = $Element.Current.ControlType.ProgrammaticName -replace 'ControlType\.', ''
    if ($name -and $name.Trim().Length -gt 0) {
        Write-Log ('      ' + ('  ' * $Depth) + $type + ': ' + $name)
    }
    $child = $walker.GetFirstChild($Element)
    while ($null -ne $child) {
        Dump-Tree $child ($Depth + 1)
        $child = $walker.GetNextSibling($child)
    }
}

Dump-Tree $win 0
Write-Log 'done'
