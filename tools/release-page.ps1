# release-page.ps1 - the numbers on the download page belong to the files.
#
# release.bat assembles the three downloads; this reads what actually landed in
# website\downloads, writes SHA256SUMS.txt beside them, and rewrites the byte
# counts, the MB figures, the SHA-256 table and the file counts on
# download.html and index.html. Hand-copied numbers drifted from the files twice
# already, so nothing here is typed by a person.
#
# Deliberately ASCII only: a .ps1 without a byte-order mark is read as ANSI by
# PowerShell 5.1, and the middle dot in the page text then stops matching.
#
# Usage: release-page.ps1 -Downloads <dir> -Web <dir>
# Exit 1 if an artifact is missing, a page pattern does not match, or the page
# does not end up carrying every file's size and hash.

param(
    [Parameter(Mandatory = $true)][string]$Downloads,
    [Parameter(Mandatory = $true)][string]$Web
)

$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$dot = [char]0x00B7          # the "middle dot" the page uses as a separator
$middot = '\u00B7'           # same character, for regex patterns

function Fail([string]$msg) {
    Write-Output "release-page: ERROR: $msg"
    exit 1
}

function Format-Bytes([long]$n) { $n.ToString('N0', $inv) }
function Format-MB([double]$mb) { $mb.ToString('N1', $inv) }

# Replace the first remaining match of $pattern with $value. Ordered patterns
# plus this helper keeps the three artifacts in document order without relying
# on scriptblocks capturing function-local counters.
function Replace-Next([string]$text, [string]$pattern, [string]$value, [string]$what) {
    $m = [regex]::Match($text, $pattern)
    if (-not $m.Success) { Fail "page has no slot left to fill for $what" }
    return $text.Substring(0, $m.Index) + $value + $text.Substring($m.Index + $m.Length)
}

if (-not (Test-Path $Downloads)) { Fail "missing folder $Downloads" }

$artifacts = @(
    @{ Name = 'installer'; File = (Get-ChildItem $Downloads -Filter 'Setup-*.exe' | Select-Object -First 1) },
    @{ Name = 'portable';  File = (Get-ChildItem $Downloads -Filter '*-portable.zip' | Select-Object -First 1) },
    @{ Name = 'source';    File = (Get-ChildItem $Downloads -Filter '*-src.zip' | Select-Object -First 1) }
)
foreach ($a in $artifacts) {
    if (-not $a.File) { Fail ("no {0} artifact in {1}" -f $a.Name, $Downloads) }
    $a.Bytes = $a.File.Length
    $a.Hash = (Get-FileHash -Path $a.File.FullName -Algorithm SHA256).Hash.ToLower()
    $a.MB = $a.Bytes / 1MB
    $a.Count = 0
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($a in $artifacts) {
    if ($a.File.Extension -eq '.zip') {
        $zip = [IO.Compression.ZipFile]::OpenRead($a.File.FullName)
        try { $a.Count = @($zip.Entries | Where-Object { $_.Name -ne '' }).Count }
        finally { $zip.Dispose() }
        if ($a.Count -lt 1) { Fail ("{0} has no entries" -f $a.File.Name) }
    }
}

# --- SHA256SUMS.txt -------------------------------------------------------
$sumLines = @()
foreach ($a in $artifacts) { $sumLines += ('{0}  {1}' -f $a.Hash, $a.File.Name) }
$sumPath = Join-Path $Downloads 'SHA256SUMS.txt'
[IO.File]::WriteAllText($sumPath, (($sumLines -join "`n") + "`n"), (New-Object Text.UTF8Encoding($false)))
foreach ($line in $sumLines) { Write-Output "sha256  $line" }

# --- the pages ------------------------------------------------------------
function Update-Page([string]$path) {
    if (-not (Test-Path $path)) { Fail "missing page $path" }
    $leaf = Split-Path $path -Leaf
    $text = [IO.File]::ReadAllText($path, [Text.Encoding]::UTF8)
    $before = $text

    # Steps 1-3 only exist on download.html: index.html names the files next to
    # their sizes instead (step 5) and has no checksum table.
    $isDownload = ($leaf -eq 'download.html')

    if ($isDownload) {
        # 1. the three "<MB> MB . <bytes> bytes" cards, in document order
        foreach ($a in $artifacts) {
            $value = '<li>' + (Format-MB $a.MB) + ' MB ' + $dot + ' ' + (Format-Bytes $a.Bytes) + ' bytes</li>'
            $text = Replace-Next $text ('<li>[\d.,]+ MB ' + $middot + ' [\d,]+ bytes</li>') $value "$leaf size card"
        }

        # 2. the byte cells of the checksum table, same order
        foreach ($a in $artifacts) {
            $text = Replace-Next $text '<td class="mono">[\d,]+</td>' ('<td class="mono">' + (Format-Bytes $a.Bytes) + '</td>') "$leaf byte cell"
        }

        # 3. the SHA-256 cells
        foreach ($a in $artifacts) {
            $text = Replace-Next $text '>[0-9a-f]{64}</td>' ('>' + $a.Hash + '</td>') "$leaf hash cell"
        }
    }

    # 4. file counts: "101 files . BSD 3-Clause", "436 KB . 101 files . ZIP",
    #    "7.5 MB . 17 files . extract to ..."
    $portable = $artifacts[1]
    $source = $artifacts[2]
    $text = [regex]::Replace($text, ('\d+ files ' + $middot + ' BSD 3-Clause'),
        ('{0} files {1} BSD 3-Clause' -f $source.Count, $dot))
    $text = [regex]::Replace($text, ('[\d.,]+ (?:MB|KB) ' + $middot + ' \d+ files ' + $middot + ' ZIP'),
        ('{0} MB {1} {2} files {3} ZIP' -f (Format-MB $source.MB), $dot, $source.Count, $dot))
    $text = [regex]::Replace($text, ('[\d.,]+ MB ' + $middot + ' \d+ files ' + $middot + ' extract'),
        ('{0} MB {1} {2} files {3} extract' -f (Format-MB $portable.MB), $dot, $portable.Count, $dot))

    # 5. the cards that name a file next to a size, e.g.
    #    "Setup-GTXBroadcast-CXX-1.2.2.exe . 9.0 MB"
    foreach ($a in $artifacts) {
        $name = [regex]::Escape($a.File.Name)
        $text = [regex]::Replace($text, ($name + ' ' + $middot + ' [\d.,]+ (?:MB|KB)'),
            ($a.File.Name + ' ' + $dot + ' ' + (Format-MB $a.MB) + ' MB'))
        $text = [regex]::Replace($text, ('[\d.,]+ (?:MB|KB) ' + $middot + ' <span class="mono">' + $name + '</span>'),
            ((Format-MB $a.MB) + ' MB ' + $dot + ' <span class="mono">' + $a.File.Name + '</span>'))
    }

    if ($text -ne $before) {
        [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding($false)))
        Write-Output ("updated {0}" -f $leaf)
    } else {
        Write-Output ("unchanged {0}" -f $leaf)
    }
}

Update-Page (Join-Path $Web 'download.html')
Update-Page (Join-Path $Web 'index.html')

# --- proof ---------------------------------------------------------------
# Read download.html back and check every artifact's numbers are on it.
$page = [IO.File]::ReadAllText((Join-Path $Web 'download.html'), [Text.Encoding]::UTF8)
foreach ($a in $artifacts) {
    if (-not $page.Contains($a.Hash)) { Fail ("{0} SHA-256 is not on download.html" -f $a.File.Name) }
    if (-not $page.Contains((Format-Bytes $a.Bytes))) { Fail ("{0} byte count is not on download.html" -f $a.File.Name) }
    Write-Output ("page ok: {0}  {1} bytes  {2} files  {3}..." -f $a.File.Name, (Format-Bytes $a.Bytes), $a.Count, $a.Hash.Substring(0, 12))
}
Write-Output 'release-page: done'
exit 0
