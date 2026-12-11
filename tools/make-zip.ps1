# make-zip.ps1 - write a ZIP whose bytes depend only on file content.
#
# Compress-Archive copies each source file's last-write time into its entry, so
# the same tree copied rather than built produced a different archive at an
# identical size. Entries here are written in sorted order with one fixed
# timestamp, which is what makes a rebuild after a file copy hash the same.
#
# Usage: make-zip.ps1 -Source <dir> -Destination <zip>
#   Entries are named relative to -Source, so pass the folder to include as the
#   archive root. Exit 0 written, 1 the folder is missing or empty.
#
# ASCII only: a .ps1 without a byte-order mark is read as ANSI by PowerShell
# 5.1, and a non-ASCII character would then stop matching.

param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Destination
)

$ErrorActionPreference = 'Stop'
$FIXED_STAMP = [DateTimeOffset]::Parse('2026-01-01T00:00:00Z',
    [Globalization.CultureInfo]::InvariantCulture)

Add-Type -AssemblyName System.IO.Compression | Out-Null

if (-not (Test-Path -LiteralPath $Source -PathType Container)) {
    Write-Output ("make-zip: ERROR: {0} is not a folder" -f $Source)
    exit 1
}

$root = (Resolve-Path -LiteralPath $Source).Path.TrimEnd('\')
$files = @(Get-ChildItem -LiteralPath $root -Recurse -File | Sort-Object -Property FullName)
if ($files.Count -eq 0) {
    Write-Output ("make-zip: ERROR: {0} has no files" -f $root)
    exit 1
}

if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Force }

$stream = [IO.File]::Create($Destination)
$zip = $null
try {
    $zip = New-Object IO.Compression.ZipArchive($stream, [IO.Compression.ZipArchiveMode]::Create, $true)
    foreach ($f in $files) {
        $entry = $zip.CreateEntry($f.FullName.Substring($root.Length + 1),
            [IO.Compression.CompressionLevel]::Optimal)
        $entry.LastWriteTime = $FIXED_STAMP
        # Not $input or $source: the first is the automatic pipeline enumerator
        # (reading it waits on stdin) and the second is this script's -Source.
        $reader = [IO.File]::OpenRead($f.FullName)
        try {
            $writer = $entry.Open()
            try { $reader.CopyTo($writer) } finally { $writer.Dispose() }
        } finally { $reader.Dispose() }
    }
} finally {
    if ($zip) { $zip.Dispose() }
    $stream.Dispose()
}

Write-Output ("make-zip: {0} entries, one fixed stamp -> {1}" -f $files.Count, (Split-Path $Destination -Leaf))
exit 0
