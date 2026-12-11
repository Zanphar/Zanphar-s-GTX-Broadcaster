# submission-ids.ps1 - the numbers a submission or a post has to quote.
#
# The setup and the portable ZIP are rebuilt on most releases, so any size or
# hash written into a note by hand goes stale silently. release.bat calls this
# after the download page is refreshed: the block below is computed from the
# files that just landed and written to a text file, ready to paste.
#
# Deliberately ASCII only: a .ps1 without a byte-order mark is read as ANSI by
# PowerShell 5.1, and a stray non-ASCII character would then stop matching.
#
# Usage: submission-ids.ps1 -Downloads <dir> -Out <txt> [-Version <ver>]
# Exit 0 written, 1 an artefact is missing.

param(
    [Parameter(Mandatory = $true)][string]$Downloads,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$utf8 = New-Object Text.UTF8Encoding($false)

if (-not (Test-Path -LiteralPath $Downloads)) {
    Write-Output ("submission-ids: ERROR: {0} does not exist" -f $Downloads)
    exit 1
}

$wanted = @(
    @{ Label = 'Setup'; Pattern = 'Setup-*.exe' },
    @{ Label = 'Portable'; Pattern = '*-portable.zip' }
)

$lines = New-Object 'System.Collections.Generic.List[string]'
if ($Version -ne '') { $lines.Add('version : ' + $Version) }
$lines.Add('written : ' + (Get-Date).ToString('yyyy-MM-dd HH:mm'))
$lines.Add('source  : hashed from the files in website\downloads, not from notes')
$lines.Add('')

foreach ($w in $wanted) {
    $file = @(Get-ChildItem -LiteralPath $Downloads -Filter $w.Pattern -File | Sort-Object Name)
    if ($file.Count -eq 0) {
        Write-Output ("submission-ids: ERROR: no {0} in {1}" -f $w.Pattern, $Downloads)
        exit 1
    }
    if ($file.Count -gt 1) {
        Write-Output ("submission-ids: ERROR: {0} files match {1} - clean the folder first" -f $file.Count, $w.Pattern)
        exit 1
    }
    $f = $file[0]
    $sha256 = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $sha1 = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA1).Hash.ToLowerInvariant()
    $lines.Add($f.Name)
    $lines.Add('  Size:    ' + $f.Length.ToString('N0', $inv) + ' bytes')
    $lines.Add('  SHA-256: ' + $sha256)
    $lines.Add('  SHA-1:   ' + $sha1)
    $lines.Add('')
}

$text = ($lines -join "`r`n").TrimEnd()
[IO.File]::WriteAllText($Out, $text + "`r`n", $utf8)
Write-Output $text
exit 0
