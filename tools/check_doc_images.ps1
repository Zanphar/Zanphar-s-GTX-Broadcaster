# Fails when a packaged markdown file links an image that the package does not
# contain. dist.bat ships markdown only (no screenshots), so a guide that starts
# pointing at docs\something.png would otherwise hand out a dead link from the
# zip. Run it against the package folder, not the source tree:
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\check_doc_images.ps1 dist
#
# Exit 0: every relative image link in the package resolves inside the package.
# Exit 1: at least one does not (each is printed as "DEAD LINK: doc -> path").
# Exit 2: the folder does not exist.
param([Parameter(Mandatory = $true)][string]$PackageDir)

if (-not (Test-Path -LiteralPath $PackageDir -PathType Container)) {
    Write-Output ("doc link check: no such folder: " + $PackageDir)
    exit 2
}

$root = (Resolve-Path -LiteralPath $PackageDir).Path
$ext = @('.png', '.jpg', '.jpeg', '.gif', '.webp', '.bmp', '.svg')
$bad = 0
$checked = 0

Get-ChildItem -LiteralPath $root -Filter *.md -Recurse -File | ForEach-Object {
    $doc = $_
    $text = Get-Content -Raw -LiteralPath $doc.FullName
    # Markdown image syntax and plain relative links to an image file both get
    # checked: ![alt](path) and [text](path). Absolute URLs (http:, data:) and
    # site-absolute paths are not package references, so they are skipped.
    $rx = [regex]'\]\(\s*<?([^)>\s]+)'
    foreach ($m in $rx.Matches($text)) {
        $target = $m.Groups[1].Value
        $path = ($target -split '[#?]')[0]
        if ([string]::IsNullOrWhiteSpace($path)) { continue }
        if ($path -match '^[a-zA-Z][a-zA-Z0-9+.-]*:') { continue }
        if ($path.StartsWith('/') -or $path.StartsWith('\')) { continue }
        if ($ext -notcontains [IO.Path]::GetExtension($path).ToLowerInvariant()) { continue }
        $checked++
        $resolved = Join-Path $doc.DirectoryName $path
        if (-not (Test-Path -LiteralPath $resolved)) {
            Write-Output ("DEAD LINK: " + $doc.FullName.Substring($root.Length + 1) + " -> " + $path)
            $bad++
        }
    }
}

if ($bad -gt 0) {
    Write-Output ("doc link check: " + $bad + " dead link(s) of " + $checked + " image link(s)")
    exit 1
}
Write-Output ("doc link check: " + $checked + " image link(s), all present")
exit 0
