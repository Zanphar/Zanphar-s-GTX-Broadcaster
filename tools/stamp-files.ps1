# stamp-files.ps1 - pin the timestamps of everything the installer reads.
#
# Inno Setup records each source file's last-write time, so compiling from files
# that were copied rather than built produced a different Setup at an almost
# identical size. release.bat runs this before ISCC, which is what makes the
# Setup depend on content alone. No file's bytes are touched.
#
# The list mirrors [Files] in installer\GTXBroadcast-cpp.iss; keep the two in
# step. docs\nv-ref is skipped because the script excludes it from the payload.
#
# Usage: stamp-files.ps1 -Root <project folder>
# Exit 0 pinned, 1 an input is missing.
#
# ASCII only: a .ps1 without a byte-order mark is read as ANSI by PowerShell
# 5.1, and a non-ASCII character would then stop matching.

param(
    [Parameter(Mandatory = $true)][string]$Root
)

$ErrorActionPreference = 'Stop'
$FIXED_STAMP = [DateTime]::Parse('2026-01-01T00:00:00Z',
    [Globalization.CultureInfo]::InvariantCulture,
    [Globalization.DateTimeStyles]::AdjustToUniversal)

$root = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\')
$items = @()

foreach ($rel in @(
        'build-cpp\GTXBroadcast.exe',
        'build-cpp\GTXBroadcast-cli.exe',
        'build-cpp\ZanpharVcam.dll',
        'build-cpp\ZanpharVcamMF.dll',
        'build-cpp\mf_register.exe',
        'third_party\onnxruntime\onnxruntime.dll',
        'models\person.onnx',
        'models\face.onnx',
        'docs')) {
    $path = Join-Path $root $rel
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Output ("stamp-files: ERROR: {0} is missing" -f $rel)
        exit 1
    }
    if (Test-Path -LiteralPath $path -PathType Container) {
        $items += @(Get-ChildItem -LiteralPath $path -Recurse -File -Force |
            Where-Object { $_.FullName -notlike '*\nv-ref\*' })
    } else {
        $items += @(Get-Item -LiteralPath $path -Force)
    }
}

foreach ($i in $items) { $i.LastWriteTimeUtc = $FIXED_STAMP }

Write-Output ("stamp-files: {0} file(s) pinned" -f $items.Count)
exit 0
