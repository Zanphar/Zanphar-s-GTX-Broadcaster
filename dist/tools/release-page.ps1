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
# does not end up carrying every file's size and hash next to its name.

param(
    [Parameter(Mandatory = $true)][string]$Downloads,
    [Parameter(Mandatory = $true)][string]$Web
)

$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$dot = [char]0x00B7          # the "middle dot" the page uses as a separator
$middot = '\u00B7'           # same character, for regex patterns
$utf8 = New-Object Text.UTF8Encoding($false)

function Fail([string]$msg) {
    Write-Output "release-page: ERROR: $msg"
    exit 1
}

function Format-Bytes([long]$n) { $n.ToString('N0', $inv) }
function Format-MB([double]$mb) { $mb.ToString('N1', $inv) }

# Fill the matches of $pattern with $values, in document order.
#
# Everything is matched up front on purpose. Replacing "the first remaining
# match" one value at a time looks equivalent but is not: a value like
# "<td class=\"mono\">9,417,177</td>" matches its own pattern, so every value
# after the first would overwrite the first cell again and the last one would
# win three times. That is exactly how the installer row once carried the source
# zip's numbers.
function Fill-InOrder([string]$text, [string]$pattern, [string[]]$values, [string]$what) {
    $matches = [regex]::Matches($text, $pattern)
    if ($matches.Count -ne $values.Count) {
        Fail ("{0}: expected {1} slots for {2}, found {3}" -f $what, $values.Count, $pattern, $matches.Count)
    }
    $sb = New-Object Text.StringBuilder
    $pos = 0
    for ($k = 0; $k -lt $values.Count; $k++) {
        $m = $matches[$k]
        [void]$sb.Append($text.Substring($pos, $m.Index - $pos))
        [void]$sb.Append($values[$k])
        $pos = $m.Index + $m.Length
    }
    [void]$sb.Append($text.Substring($pos))
    return $sb.ToString()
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
[IO.File]::WriteAllText($sumPath, (($sumLines -join "`n") + "`n"), $utf8)
foreach ($line in $sumLines) { Write-Output "sha256  $line" }

# --- the pages ------------------------------------------------------------
function Update-Page([string]$path) {
    if (-not (Test-Path $path)) { Fail "missing page $path" }
    $leaf = Split-Path $path -Leaf
    $text = [IO.File]::ReadAllText($path, [Text.Encoding]::UTF8)
    $before = $text
    $portable = $artifacts[1]
    $source = $artifacts[2]

    # Steps 1-3 exist only on download.html: index.html names each file next to
    # its size (step 4) and has no checksum table.
    if ($leaf -eq 'download.html') {
        # 1. the three "<MB> MB . <bytes> bytes" cards, in row order
        $cards = @()
        foreach ($a in $artifacts) {
            $cards += '<li>' + (Format-MB $a.MB) + ' MB ' + $dot + ' ' + (Format-Bytes $a.Bytes) + ' bytes</li>'
        }
        $text = Fill-InOrder $text ('<li>[\d.,]+ MB ' + $middot + ' [\d,]+ bytes</li>') $cards "$leaf size cards"

        # 2. the byte cells of the checksum table, same order
        $cells = @()
        foreach ($a in $artifacts) { $cells += '<td class="mono">' + (Format-Bytes $a.Bytes) + '</td>' }
        $text = Fill-InOrder $text '<td class="mono">[\d,]+</td>' $cells "$leaf byte cells"

        # 3. the SHA-256 cells
        $hashes = @()
        foreach ($a in $artifacts) { $hashes += '>' + $a.Hash + '</td>' }
        $text = Fill-InOrder $text '>[0-9a-f]{64}</td>' $hashes "$leaf hash cells"
    }

    # 4. the cards that name a file next to a size, e.g.
    #    "Setup-GTXBroadcast-CXX-1.2.2.exe . 9.0 MB"
    foreach ($a in $artifacts) {
        $name = [regex]::Escape($a.File.Name)
        $text = [regex]::Replace($text, ($name + ' ' + $middot + ' [\d.,]+ (?:MB|KB)'),
            ($a.File.Name + ' ' + $dot + ' ' + (Format-MB $a.MB) + ' MB'))
        $text = [regex]::Replace($text, ('[\d.,]+ (?:MB|KB) ' + $middot + ' <span class="mono">' + $name + '</span>'),
            ((Format-MB $a.MB) + ' MB ' + $dot + ' <span class="mono">' + $a.File.Name + '</span>'))
    }

    # 5. file counts: "101 files . BSD 3-Clause", "436 KB . 101 files . ZIP",
    #    "7.2 MB . 17 files . extract to ..."
    $text = [regex]::Replace($text, ('\d+ files ' + $middot + ' BSD 3-Clause'),
        ('{0} files {1} BSD 3-Clause' -f $source.Count, $dot))
    $text = [regex]::Replace($text, ('[\d.,]+ (?:MB|KB) ' + $middot + ' \d+ files ' + $middot + ' ZIP'),
        ('{0} MB {1} {2} files {3} ZIP' -f (Format-MB $source.MB), $dot, $source.Count, $dot))
    $text = [regex]::Replace($text, ('[\d.,]+ MB ' + $middot + ' \d+ files ' + $middot + ' extract'),
        ('{0} MB {1} {2} files {3} extract' -f (Format-MB $portable.MB), $dot, $portable.Count, $dot))

    if ($text -ne $before) {
        [IO.File]::WriteAllText($path, $text, $utf8)
        Write-Output ("updated {0}" -f $leaf)
    } else {
        Write-Output ("unchanged {0}" -f $leaf)
    }
}

Update-Page (Join-Path $Web 'download.html')
Update-Page (Join-Path $Web 'index.html')

# --- proof ---------------------------------------------------------------
# Read download.html back: each file's name must be followed by its own byte
# count and its own hash, in that row's neighbourhood.
$page = [IO.File]::ReadAllText((Join-Path $Web 'download.html'), [Text.Encoding]::UTF8)
$t0 = $page.IndexOf('Checksums for this release')
$t1 = $page.IndexOf('</table>', [Math]::Max($t0, 0))
if ($t0 -lt 0 -or $t1 -lt 0) { Fail 'download.html has no checksum table to verify' }
$table = $page.Substring($t0, $t1 - $t0)
foreach ($a in $artifacts) {
    $at = $table.IndexOf('>' + $a.File.Name + '<')
    if ($at -lt 0) { Fail ("{0} has no row in the checksum table" -f $a.File.Name) }
    $len = [Math]::Min(900, $table.Length - $at)
    $row = $table.Substring($at, $len)
    if (-not $row.Contains((Format-Bytes $a.Bytes))) { Fail ("{0} row does not carry its byte count" -f $a.File.Name) }
    if (-not $row.Contains($a.Hash)) { Fail ("{0} row does not carry its SHA-256" -f $a.File.Name) }
    Write-Output ("page ok: {0}  {1} bytes  {2} files  {3}..." -f $a.File.Name, (Format-Bytes $a.Bytes), $a.Count, $a.Hash.Substring(0, 12))
}
$sums = [IO.File]::ReadAllText($sumPath, [Text.Encoding]::UTF8)
foreach ($a in $artifacts) {
    if (-not $sums.Contains($a.Hash + '  ' + $a.File.Name)) { Fail ("SHA256SUMS.txt is missing {0}" -f $a.File.Name) }
}
Write-Output 'release-page: done'
exit 0
