# sign-payload.ps1 - sign the binaries that end up in the portable zip.
#
# release.bat signs here, before it stages the portable folder, because the
# installer is compiled after the zip is packed: ISCC's signonce flags would
# otherwise rewrite the build output too late, and the zip would ship unsigned
# binaries that no longer match what the installer writes.
#
# The command comes from the environment, never from this file:
#   GTX_SIGN_CMD   signtool command ending in $f; write quotes as $q
#                  e.g. signtool.exe sign /fd sha256 /tr <ts> /td sha256 $f
# Unset -> a note, exit 0, and the release stays unsigned.
#
# Deliberately ASCII only: a .ps1 without a byte-order mark is read as ANSI by
# PowerShell 5.1, and a stray non-ASCII character would then stop matching.
#
# Usage: sign-payload.ps1 -Files <path>;<path>;...
# Exit 0 signed (or nothing to do), 1 a file is missing, the command failed,
# or the file is not validly signed afterwards.

param(
    [Parameter(Mandatory = $true)][string]$Files
)

$ErrorActionPreference = 'Stop'

if (-not $env:GTX_SIGN_CMD) {
    Write-Output 'sign-payload: GTX_SIGN_CMD is not set - build stays unsigned'
    exit 0
}

$list = @($Files.Split(';') | Where-Object { $_.Trim() -ne '' })
if ($list.Count -eq 0) {
    Write-Output 'sign-payload: ERROR: no files given'
    exit 1
}

foreach ($f in $list) {
    $path = $f.Trim()
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Output ("sign-payload: ERROR: {0} does not exist" -f $path)
        exit 1
    }
    $full = (Resolve-Path -LiteralPath $path).Path

    # $q and $f are Inno's placeholders; the same profile drives ISCC, so keep
    # their meaning here instead of inventing a second syntax.
    $cmd = $env:GTX_SIGN_CMD.Replace('$q', '"').Replace('$f', ('"' + $full + '"'))
    Write-Output ("sign-payload: signing {0}" -f $full)
    cmd /c $cmd
    if ($LASTEXITCODE -ne 0) {
        Write-Output ("sign-payload: ERROR: the sign command exited {0} for {1}" -f $LASTEXITCODE, $full)
        exit 1
    }

    $sig = Get-AuthenticodeSignature -LiteralPath $full
    if ($sig.Status -ne 'Valid') {
        Write-Output ("sign-payload: ERROR: {0} is {1} after signing" -f $full, $sig.Status)
        exit 1
    }
    Write-Output ("sign-payload: {0} is signed" -f $full)
}

Write-Output ("sign-payload: {0} file(s) signed" -f $list.Count)
exit 0
