<#
.SYNOPSIS
    Dump the Windows Camera app's window and UI Automation tree.

.DESCRIPTION
    Diagnostic for the "Camera app hangs when the Frame Server is broken" case:
    it shows whether the app has a window at all, whether that window is
    responding, and which controls/error text the UIA tree exposes.

    Steps:
      1  load the UIAutomation assemblies and the Win32 window helpers
      2  find the WindowsCamera process(es)
      3  enumerate their top-level windows (class, title, visibility)
      4  walk the UI Automation tree of the first one, printing named controls

.PARAMETER LogPath
    Log file; defaults to camera-ui-dump.log next to this script.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\camera-ui-dump.ps1
#>
[CmdletBinding()]
param(
    [string]$LogPath = '',
    # Resolved in the body: $PSScriptRoot is not populated when parameter
    # defaults are evaluated under -File.
    [switch]$Help
)

if ($Help) {
    @'
camera-ui-dump.ps1 - window and UIA tree of the running Windows Camera app

  -LogPath <file>   log file (default: camera-ui-dump.log next to this script)
  -Help             this text

Run it while the Camera app is open. Read-only: it touches no windows.
'@
    exit 0
}

if (-not $LogPath) { $LogPath = Join-Path -Path $PSScriptRoot -ChildPath 'camera-ui-dump.log' }

$script:LogFile = $LogPath
$script:StepNo  = 0
$script:StepMax = 4

function Write-Log {
    <# Timestamped line to console and log file, identical in both. #>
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
Write-Log '==== camera-ui-dump.ps1 ====' 'White'

# ---------------------------------------------------------------------------
# 1. Assemblies + helpers. The C# block only wraps EnumWindows/GetWindowText/
#    GetClassName/IsWindowVisible, which PowerShell cannot call directly.
# ---------------------------------------------------------------------------
Write-Step 'loading UIAutomation and the Win32 window helpers'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes

Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public class Win32Win {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    public static List<IntPtr> ForPid(uint target) {
        var found = new List<IntPtr>();
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == target) found.Add(h);
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static string Text(IntPtr h) {
        var sb = new StringBuilder(1024); GetWindowTextW(h, sb, 1024); return sb.ToString();
    }
    public static string Cls(IntPtr h) {
        var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString();
    }
}
"@

# ---------------------------------------------------------------------------
# 2. The app process. A hung app is exactly what this looks for, so a missing
#    process is a valid result, not an error.
# ---------------------------------------------------------------------------
Write-Step 'looking for the WindowsCamera process'
$procs = @(Get-Process WindowsCamera -ErrorAction SilentlyContinue)
if ($procs.Count -eq 0) {
    Write-Log '      no WindowsCamera process running - start the Camera app first'
    Write-Log 'done'
    exit 0
}
foreach ($p in $procs) {
    Write-Log ("      pid {0} responding={1}" -f $p.Id, $p.Responding)
}

# ---------------------------------------------------------------------------
# 3. Top-level windows of that process, including invisible ones: a window
#    that exists but never shows up is itself the symptom.
# ---------------------------------------------------------------------------
Write-Step 'enumerating top-level windows'
foreach ($p in $procs) {
    foreach ($h in [Win32Win]::ForPid([uint32]$p.Id)) {
        $vis = [Win32Win]::IsWindowVisible($h)
        Write-Log ("      hwnd {0} visible={1} class={2} title='{3}'" -f $h, $vis, [Win32Win]::Cls($h), [Win32Win]::Text($h))
    }
}

# ---------------------------------------------------------------------------
# 4. UIA tree, which is where an error message would surface as text.
# ---------------------------------------------------------------------------
Write-Step 'walking the UI Automation tree'
$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $procs[0].Id)
$win = [System.Windows.Automation.AutomationElement]::RootElement.FindFirst([System.Windows.Automation.TreeScope]::Children, $cond)
if ($null -eq $win) {
    Write-Log '      UIA: no top-level window for that pid'
    Write-Log 'done'
    exit 0
}
Write-Log ("      UIA window name: " + $win.Current.Name)

$walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker

function Dump-Tree {
    <# Depth-limited pre-order walk; only named elements are printed. #>
    param($Element, [int]$Depth)
    if ($Depth -gt 12) { return }
    $name = $Element.Current.Name
    $type = $Element.Current.ControlType.ProgrammaticName -replace 'ControlType\.', ''
    if ($name -and $name.Trim().Length -gt 0) {
        Write-Log ('      ' + ('  ' * $Depth) + $type + ' : ' + $name)
    }
    $child = $walker.GetFirstChild($Element)
    while ($null -ne $child) {
        Dump-Tree $child ($Depth + 1)
        $child = $walker.GetNextSibling($child)
    }
}

Dump-Tree $win 0
Write-Log 'done'
