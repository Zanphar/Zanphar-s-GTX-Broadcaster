# set-version.ps1 - write one version into every file that names it.
#
# CMakeLists.txt is the only place a person edits the version. release.bat
# reads it from there and calls this script, which puts that same number into
# the Inno Setup script, FILE_ID.DIZ, README-PORTABLE.txt and the four pages.
# The exe version resource is not listed: src/app.rc.in carries @PROJECT_VERSION@
# and CMake fills it in at configure time, so every build - not only a release -
# reports the version CMakeLists.txt names.
#
# Left alone on purpose: numbers that are history ("Upgrading from 1.2.0 or an
# earlier 1.2.2"), and the byte sizes, hashes and file counts, which
# tools/release-page.ps1 writes from the built files. A last pass looks for any
# version left in the pages that is not this one, so a pattern that stops
# matching fails the release instead of shipping a page with two versions.
#
# Deliberately ASCII only: a .ps1 without a byte-order mark is read as ANSI by
# PowerShell 5.1, and a stray non-ASCII character would then stop matching.
#
# Usage: set-version.ps1 -Version <x.y.z> -Root <project> [-Date "11 December 2026"]
# Exit 0 written, 1 a file is missing, a required rewrite did not take, or a
# stale version is still there.

param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$Root,
    [string]$Date = ''
)

$ErrorActionPreference = 'Stop'
$utf8 = New-Object Text.UTF8Encoding($false)

function Fail([string]$msg) {
    Write-Host "set-version: ERROR: $msg"
    exit 1
}

if ($Version -notmatch '^\d+\.\d+\.\d+$') { Fail "version must look like 1.2.3, got '$Version'" }
if ($Date -eq '') {
    $Date = (Get-Date).ToString('d MMMM yyyy', [Globalization.CultureInfo]::GetCultureInfo('en-US'))
}
if (-not (Test-Path -LiteralPath $Root)) { Fail "missing folder $Root" }

# Replace every match of $pattern and report the count. A pattern that matches
# nothing is not an error here: not every page names every file.
# Every convenience line goes to the host, never to the pipeline: anything
# written there would be captured by "$text = Fill ..." and turn the file text
# into an array, which is what made the first version of this script do nothing.
function Fill([string]$text, [string]$pattern, [string]$replacement, [string]$what) {
    $n = [regex]::Matches($text, $pattern).Count
    if ($n -gt 0) { Write-Host ("  {0}: {1} x {2}" -f $what, $n, $pattern) }
    return [regex]::Replace($text, $pattern, $replacement)
}

function Read-Text([string]$rel) {
    $p = Join-Path $Root $rel
    if (-not (Test-Path -LiteralPath $p)) { Fail "missing $rel" }
    return [IO.File]::ReadAllText($p)
}

function Save-Text([string]$rel, [string]$text) {
    $p = Join-Path $Root $rel
    if ([IO.File]::ReadAllText($p) -eq $text) { Write-Host "  $rel unchanged"; return }
    [IO.File]::WriteAllText($p, $text, $utf8)
    Write-Host "  $rel written"
}

# Any x.y.z left that is not this version, except the history lines below:
# the upgrade note, the changelog line on Resources, Defender's signature
# version, "Upgrades over 1.2.0" and the one-line release summary.
function Check-No-StaleVersion([string]$rel, [string]$text) {
    $bad = @()
    foreach ($m in [regex]::Matches($text, '\d+\.\d+\.\d+')) {
        if ($m.Value -eq $Version) { continue }
        $lineStart = $text.LastIndexOf("`n", $m.Index) + 1
        $lineEnd = $text.IndexOf("`n", $m.Index)
        if ($lineEnd -lt 0) { $lineEnd = $text.Length }
        $line = $text.Substring($lineStart, $lineEnd - $lineStart)
        # History and other numbers that look like a version: the upgrade note,
        # the changelog line, Defender's signature version.
        if ($line -match 'Upgrading from|watermark|signatures|Upgrades over|fixed the preview|mouse fix') { continue }
        $bad += ($m.Value + ' -> ' + $line.Trim())
    }
    if ($bad.Count -gt 0) {
        foreach ($b in $bad) { Write-Host "  stale: $b" }
        Fail ("{0} still names {1} - the pattern for it no longer matches" -f $rel, $bad[0])
    }
}

$verRe = '\d+\.\d+\.\d+'
# The pages separate those numbers with a middle dot. This file is ASCII, so the
# character is made, not typed.
$dot = [char]0x00B7

# ---- Inno Setup script: the version it installs and the setup's file name ----
$iss = Read-Text 'installer\GTXBroadcast-cpp.iss'
# The .iss and the .diz keep CRLF line endings, and "$" does not match in front
# of "\r\n" the way it does in front of "\n": these patterns stop at the line's
# own characters instead of using an anchor.
$iss = Fill $iss ('(?m)^#define MyAppVersion "[^"\r\n]*"') ('#define MyAppVersion "' + $Version + '"') 'iss MyAppVersion'
$iss = Fill $iss '(?m)^OutputBaseFilename=Setup-GTXBroadcast-CXX-[^\r\n]*' ('OutputBaseFilename=Setup-GTXBroadcast-CXX-' + $Version) 'iss OutputBaseFilename'
if ($iss -notmatch ('MyAppVersion "' + [regex]::Escape($Version) + '"')) { Fail 'the .iss did not take the new version' }
if ($iss -notmatch ('OutputBaseFilename=Setup-GTXBroadcast-CXX-' + [regex]::Escape($Version))) { Fail 'the .iss setup name did not change' }
Save-Text 'installer\GTXBroadcast-cpp.iss' $iss

# ---- FILE_ID.DIZ: one line, the name and the version -----------------------
$diz = Read-Text 'FILE_ID.DIZ'
$diz = Fill $diz "(?m)^Zanphar's GTX Broadcaster v[^\r\n]*" ("Zanphar's GTX Broadcaster v" + $Version) 'FILE_ID.DIZ title'
if ($diz -notmatch ([regex]::Escape("Zanphar's GTX Broadcaster v" + $Version))) { Fail 'FILE_ID.DIZ did not take the new version' }
Save-Text 'FILE_ID.DIZ' $diz

# ---- README-PORTABLE.txt: header line and its rule -----------------------
$head = "Zanphar's GTX Broadcaster $Version - portable build"
$portable = Read-Text 'README-PORTABLE.txt'
$portable = Fill $portable "(?m)^Zanphar's GTX Broadcaster [\d.]+ - portable build" $head 'portable header'
$portable = Fill $portable '(?m)^=+' ('=' * $head.Length) 'portable header rule'
if (-not $portable.Contains($head)) { Fail 'README-PORTABLE.txt did not take the new version' }
Save-Text 'README-PORTABLE.txt' $portable

# ---- the four pages -------------------------------------------------------
# The separator in "Release 1.2.3 <dot> 11 December 2026" is a middle dot, which
# this ASCII-only script cannot spell: "." in the pattern matches it.
foreach ($page in @('website\download.html', 'website\index.html',
                    'website\features.html', 'website\resources.html')) {
    $text = Read-Text $page
    $text = Fill $text ('Setup-GTXBroadcast-CXX-' + $verRe) ('Setup-GTXBroadcast-CXX-' + $Version) 'setup name'
    $text = Fill $text ('GTXBroadcaster-' + $verRe + '-portable') ('GTXBroadcaster-' + $Version + '-portable') 'portable name'
    $text = Fill $text ('GTXBroadcaster-' + $verRe + '-src') ('GTXBroadcaster-' + $Version + '-src') 'source name'
    $text = Fill $text ('Release ' + $verRe + ' . \d+ \w+ \d{4}') ("Release $Version $dot $Date") 'release line'
    $text = Fill $text ('Version ' + $verRe + ' . \d+ \w+ \d{4}') ("Version $Version $dot $Date") 'footer'
    $text = Fill $text ('(Get|Download Setup|Download portable|Download source|Download) ' + $verRe) ('$1 ' + $Version) 'version labels'
    $text = Fill $text ("GTX Broadcaster " + $verRe + " as") ("GTX Broadcaster $Version as") 'meta description'
    $text = Fill $text ("GTX Broadcaster " + $verRe + "</em>") ("GTX Broadcaster $Version</em>") 'uninstall entry name'
    $text = Fill $text ('published with ' + $verRe) ("published with $Version") 'checksum intro'
    $text = Fill $text ('Same ' + $verRe + ' build') ("Same $Version build") 'build sentence'
    $text = Fill $text ('\bv' + $verRe + '\b') ('v' + $Version) 'eyebrow'
    $text = Fill $text ('"n">' + $verRe + '<') ('"n">' + $Version + '<') 'release stat'
    Check-No-StaleVersion $page $text
    Save-Text $page $text
}

Write-Output "set-version: $Version ($Date)"
exit 0
