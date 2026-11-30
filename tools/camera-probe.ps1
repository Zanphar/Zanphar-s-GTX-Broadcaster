<#
.SYNOPSIS
    The one camera-state parser used by the repair scripts.

.DESCRIPTION
    Everything is discovered at runtime; nothing is tied to one machine or one
    camera model:
      * the device is the first Camera-class device pnputil reports
      * its companion services come from that device's own CompanionServiceList
      * its interfaces are the ones belonging to that device instance

    IMPORTANT: stdout is a DATA CHANNEL, not a report. The .cmd scripts parse
    it, so this file must never print decoration to stdout. Its own progress
    goes to -LogPath (file) and, on demand, to the console via -Verbose.

    Output on stdout:
        DEV=<device instance id>
        COMPANION=<service name>        (zero or more)
          <Status>  <kind>              <interface GUID>
          ...

    Exit codes:
        3  no Camera-class device
        0  table produced

.PARAMETER LogPath
    Append timestamped step lines to this file. Empty means no log file.

.PARAMETER Help
    Show usage and exit.

.EXAMPLE
    .\camera-probe.ps1
    .\camera-probe.ps1 -LogPath .\fix-camera-stack.log -Verbose
#>
[CmdletBinding()]
param(
    [string]$LogPath = '',
    [switch]$Help
)

if ($Help) {
    @'
camera-probe.ps1 - machine-readable camera state for the repair scripts

  -LogPath <file>   append timestamped steps to this file (default: none)
  -Verbose          also show those steps on the console
  -Help             this text

Writes on stdout (parsed by the .cmd scripts, do not decorate):
  DEV=<device instance id>
  COMPANION=<service name>     (zero or more)
    <Status>  <kind>  <interface guid>     (one per interface)
Exit code 3 means "no Camera-class device".
'@
    exit 0
}

$script:LogFile = $LogPath
$script:StepNo  = 0
$script:StepMax = 4

function Write-ProbeLog {
    <#
        Step line to the log file, and to the console only with -Verbose.
        Never to stdout: that stream is the parser's data output.
    #>
    param([string]$Text)
    $line = '[{0}] camera-probe: {1}' -f (Get-Date -Format 'HH:mm:ss'), $Text
    Write-Verbose $line
    if ($script:LogFile) {
        try { Add-Content -LiteralPath $script:LogFile -Value $line -Encoding utf8 } catch { }
    }
}

function Write-ProbeStep {
    param([string]$Text)
    $script:StepNo++
    Write-ProbeLog ("({0}/{1}) {2}" -f $script:StepNo, $script:StepMax, $Text)
}

# Reading a missing registry key or an absent WMI value is a normal result here,
# so non-terminating errors are suppressed; the exit code carries the verdict.
$ErrorActionPreference = 'SilentlyContinue'

# KSCATEGORY_* of interest, for readable labels. Anything else prints "other".
$kinds = @{
    '{65e8773d-8f56-11d0-a3b9-00a0c9223196}' = 'capture'
    '{65e8773e-8f56-11d0-a3b9-00a0c9223196}' = 'render'
    '{e5323777-f976-4f5b-9b55-b94699c46e44}' = 'video camera'
    '{cc7bfb41-f175-11d1-a392-00e0291f3959}' = 'video (legacy)'
    '{6994ad05-93ef-11d0-a3cc-00a0c9223196}' = 'audio'
}

# ---------------------------------------------------------------------------
# 1. The device: first Camera-class entry pnputil reports.
# ---------------------------------------------------------------------------
Write-ProbeStep 'locating the Camera-class device'
$dev = $null
foreach ($line in (pnputil /enum-devices /class Camera 2>$null)) {
    if ($line -match '^Instance ID:\s*(\S+)') { $dev = $matches[1]; break }
}
if (-not $dev) {
    # Exit 3 is the documented "nothing to repair" signal for both callers.
    Write-ProbeLog 'no Camera-class device - exiting 3'
    exit 3
}
"DEV=$dev"
Write-ProbeLog "device: $dev"

# ---------------------------------------------------------------------------
# 2. Companion services the device declares, e.g. a UMDF companion whose
#    absence leaves every capture interface disabled. Read from the device
#    itself, so no service name is baked into this file or into the scripts.
# ---------------------------------------------------------------------------
Write-ProbeStep 'reading the declared companion services'
$seen = @{}
$base = "HKLM:\SYSTEM\CurrentControlSet\Enum\$dev\Device Parameters\WUDF\CompanionConfigurations"
$companionCount = 0
foreach ($cfg in (Get-ChildItem $base)) {
    foreach ($s in @((Get-ItemProperty $cfg.PSPath).CompanionServiceList)) {
        $name = "$s".Trim()
        if ($name -and -not $seen[$name]) {
            $seen[$name] = $true
            $companionCount++
            "COMPANION=$name"
        }
    }
}
Write-ProbeLog "companion services declared: $companionCount"

# ---------------------------------------------------------------------------
# 3. Interfaces belonging to this device instance.
# ---------------------------------------------------------------------------
Write-ProbeStep 'enumerating interfaces for this device'
$status = ''
$path = ''
$ifCount = 0
foreach ($line in (pnputil /enum-interfaces 2>$null)) {
    if ($line -match '^Interface Status:\s*(\S+)') { $status = $matches[1]; continue }
    if ($line -match '^Interface Path:\s*(\S+)') { $path = $matches[1]; continue }
    if ($line -match '^Device Instance ID:\s*(\S+)') {
        if ($matches[1] -ne $dev) { continue }
        # ...\usb#...#...#{GUID}\GLOBAL -> the node GUID is the last #-segment
        $guid = $path
        if ($path -match '#(\{[0-9a-fA-F-]+\})[^#]*$') { $guid = $matches[1].ToLower() }
        $kind = $kinds[$guid]
        if (-not $kind) { $kind = 'other' }
        $ifCount++
        '  {0,-8} {1,-13} {2}' -f $status, $kind, $guid
    }
}
Write-ProbeLog "interfaces reported for this device: $ifCount"

# ---------------------------------------------------------------------------
# 4. Done. The caller derives health from the interface lines alone, so the
#    listing and the verdict can never disagree.
# ---------------------------------------------------------------------------
Write-ProbeStep 'done'
exit 0
