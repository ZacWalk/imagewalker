#requires -Version 7.4
# Publishes one product folder that tools\package-release.ps1 wrote as a GitHub release: it tags the commit the
# package was built from and uploads the setups, the portable ZIPs, SHA256SUMS.txt and imagewalker-release.json.
# ImageWalker 3.0 becomes the repository's latest release; the Legacy Collection never does (docs/deployment.md).
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$PackageDirectory,
    # Markdown saying what changed, for the top of the notes; the script adds the downloads and the source.
    [string]$NotesFile,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = Split-Path $PSScriptRoot
$repository = 'ZacWalk/imagewalker'
$package = (Resolve-Path -LiteralPath $PackageDirectory).Path
$manifestPath = Join-Path $package 'imagewalker-release.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json -AsHashtable
if ($manifest.schema -ne 1 -or $manifest.product -notin '3.0', 'legacy') { throw "Not an ImageWalker package: $package" }
if (-not $manifest.signed) { throw 'The package is unsigned: package the release with a certificate.' }

$assets = foreach ($name in $manifest.files.Keys) {
    $path = Join-Path $package $name
    $expected = $manifest.files[$name]
    if ((Get-Item -LiteralPath $path).Length -ne $expected.bytes -or
        (Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant() -ne $expected.sha256) {
        throw "Size or SHA-256 mismatch: $name"
    }
    if ($name -like '*.exe') {
        $signature = Get-AuthenticodeSignature -LiteralPath $path
        if ($signature.Status -ne 'Valid' -or -not $signature.TimeStamperCertificate) {
            throw "No valid timestamped signature: $name"
        }
    }
    $path
}
$assets = @($assets) + (Join-Path $package 'SHA256SUMS.txt') + $manifestPath

git -C $root fetch --quiet origin
if (-not (git -C $root branch -r --contains $manifest.commit)) { throw "Push $($manifest.commit) first." }
if (git -C $root ls-remote --tags origin "refs/tags/$($manifest.tag)") { throw "Tag $($manifest.tag) already exists." }

$setups = @($manifest.files.Keys | Where-Object { $_ -like '*.exe' })
$zips = @($manifest.files.Keys | Where-Object { $_ -like '*.zip' })
# The 32-bit build's files end in -x86, and the 64-bit build's keep the product's names.
$bits = { param([string]$Name) if ($Name -like '*-x86.*') { '32-bit' } else { '64-bit' } }
$setupLine = if ($setups.Count -eq 1) {
    "- ``$($setups[0])`` installs for the current user, without administrator rights, and picks the 32-bit or 64-bit build for the PC."
} else {
    '- Setup installs for the current user, without administrator rights: ' +
        (($setups | ForEach-Object { "``$_`` on $(& $bits $_) Windows" }) -join ', ') + '.'
}
$zipLine = '- Each portable ZIP holds one build, to extract to a writable folder: ' +
    (($zips | ForEach-Object { "``$_`` the $(& $bits $_) build" }) -join ', ') + '.'
$title = if ($manifest.product -eq '3.0') { "ImageWalker $($manifest.version)" } else { "$($manifest.name) $($manifest.version)" }
$sources = foreach ($name in $manifest.dependencies.Keys) {
    $value = $manifest.dependencies[$name]
    switch ($name) {
        'libopenmpt' { "- [libopenmpt $([regex]::Match($value, 'libopenmpt-([\d.]+)').Groups[1].Value)]($value)" }
        'hunspell' { "- [Hunspell $value](https://github.com/hunspell/hunspell/releases/tag/v$value)" }
        'ffmpeg' { "- [FFmpeg $($value.Substring(0, 7))](https://github.com/FFmpeg/FFmpeg/commit/$value)" }
        default { "- [$name $($value.Substring(0, 7))](https://github.com/ZacWalk/$name/commit/$value)" }
    }
}
$notes = @()
if ($NotesFile) { $notes += (Get-Content -LiteralPath $NotesFile -Raw).TrimEnd(), '' }
$notes += @(
    '### Downloads'
    ''
    $setupLine
    $zipLine
    ''
    'All run on Windows 10 and 11. `SHA256SUMS.txt` lists their SHA-256 hashes.'
    ''
    '### Source'
    ''
    "Built from $($manifest.commit), which the tag ``$($manifest.tag)`` names, with these dependencies:"
    ''
) + $sources + @(
    ''
    "[docs/build.md](https://github.com/$repository/blob/$($manifest.tag)/docs/build.md) describes the build, and relinking with modified libraries."
)
$latest = if ($manifest.product -eq '3.0') { '--latest' } else { '--latest=false' }
$notesPath = Join-Path ([IO.Path]::GetTempPath()) "imagewalker-notes-$([guid]::NewGuid().ToString('N')).md"
Set-Content -LiteralPath $notesPath -Value $notes -Encoding utf8
try {
    $arguments = @('release', 'create', $manifest.tag, '--repo', $repository, '--target', $manifest.commit,
        '--title', $title, '--notes-file', $notesPath, $latest) + $assets
    if ($DryRun) {
        Write-Host "gh $($arguments -join ' ')"
        Get-Content -LiteralPath $notesPath | Write-Host
        return
    }
    gh @arguments
} finally {
    Remove-Item -LiteralPath $notesPath -ErrorAction SilentlyContinue
}
