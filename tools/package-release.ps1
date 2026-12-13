#requires -Version 7.4
# Builds, tests, signs and packages ImageWalker's two products from this checkout: ImageWalker 3.0, and the Legacy
# Collection of 1.0, 2.0, 2.2 and 2.3. Each gets its setups, a portable ZIP of each build, SHA256SUMS.txt and
# imagewalker-release.json in a folder of its own, which tools\publish-release.ps1 publishes (docs/deployment.md).
[CmdletBinding()]
param(
    [ValidatePattern('^[0-9A-Fa-f]{40}$')]
    [string]$CertificateThumbprint,
    [Parameter(Mandatory)]
    [ValidatePattern('^20\d\d\.(1[0-2]|[1-9])(\.[1-9]\d*)?$')]
    [string]$LegacyVersion,
    [string]$OutputDirectory,
    [ValidateRange(1, 64)]
    [int]$Jobs = 6,
    # Packages any tree without signing, to test setup and packaging; publish-release.ps1 refuses the result.
    [switch]$Unsigned,
    # Reports the products, versions and commit, and builds nothing.
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = Split-Path $PSScriptRoot
$architectures = 'x86', 'x64'
$timestamp = 'http://timestamp.sectigo.com/?td=sha256'

function Get-Pattern([string]$Path, [string]$Pattern) {
    $match = [regex]::Match((Get-Content -LiteralPath (Join-Path $root $Path) -Raw), $Pattern)
    if (-not $match.Success) { throw "No match for $Pattern in $Path." }
    $match.Groups[1].Value
}

# 3.0's version is the one its executable carries; the Legacy Collection's is the setup's own, dated.
$iw30Version = Get-Pattern 'src30\CMakeLists.txt' '(?m)^set\(IW30_VERSION (\d+\.\d+\.\d+\.\d+)\)'
$legacyNumeric = (@($LegacyVersion.Split('.')) + @('0', '0'))[0..3] -join '.'
# A portable ZIP of each build, and for ImageWalker 3.0 a setup of each, which installs on its own Windows alone; the
# Legacy Collection's one setup carries both builds and installs the one for the PC. The 64-bit build's files keep the
# names earlier releases gave the ones carrying both - the setup ImageWalker 3.0.0.9 and earlier update from - and the
# 32-bit build's end in -x86.
$products = @(
    [pscustomobject]@{
        Key = '3.0'; Id = '30'; Name = 'ImageWalker 3.0'; Editions = @(30); Version = $iw30Version
        Numeric = $iw30Version; Tag = "v$iw30Version"; Readme = 'Setup\Readme-3.0.txt'
        Setups = @(
            [pscustomobject]@{ Arch = 'x64'; Name = 'imagewalker-3.0-setup.exe' }
            [pscustomobject]@{ Arch = 'x86'; Name = 'imagewalker-3.0-setup-x86.exe' }
        )
        Zips = @(
            [pscustomobject]@{ Arch = 'x64'; Name = 'imagewalker-3.0-portable.zip' }
            [pscustomobject]@{ Arch = 'x86'; Name = 'imagewalker-3.0-portable-x86.zip' }
        )
    }
    [pscustomobject]@{
        Key = 'legacy'; Id = 'legacy'; Name = 'ImageWalker Legacy Collection'; Editions = @(10, 20, 22, 23)
        Version = $LegacyVersion; Numeric = $legacyNumeric; Tag = "legacy-$LegacyVersion"; Readme = 'Setup\Readme-legacy.txt'
        Setups = @([pscustomobject]@{ Arch = $null; Name = 'imagewalker-legacy-setup.exe' })
        Zips = @(
            [pscustomobject]@{ Arch = 'x64'; Name = 'imagewalker-legacy-portable.zip' }
            [pscustomobject]@{ Arch = 'x86'; Name = 'imagewalker-legacy-portable-x86.zip' }
        )
    }
)

$commit = (git -C $root rev-parse HEAD).Trim()
$changes = @(git -C $root status --porcelain)
git -C $root fetch --quiet origin
$published = [bool](git -C $root branch -r --contains $commit)
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $root "out\release-$(Get-Date -Format 'yyyyMMdd-HHmmss')"
}
$release = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if ($DryRun) {
    [ordered]@{
        commit = $commit; clean = $changes.Count -eq 0; published = $published; signed = -not $Unsigned; output = $release
        products = @($products | ForEach-Object {
            [ordered]@{ product = $_.Key; version = $_.Version; tag = $_.Tag; files = @($_.Setups.Name) + @($_.Zips.Name) }
        })
    } | ConvertTo-Json -Depth 4
    return
}
if (-not $Unsigned) {
    if (-not $CertificateThumbprint) { throw 'Give -CertificateThumbprint, or -Unsigned for a test package.' }
    if ($changes) { throw 'Commit every change first: a release is built from a clean checkout.' }
    if (-not $published) { throw "Push $commit first: each release tags a commit on GitHub." }
}
if (Test-Path -LiteralPath $release) { throw "Release output already exists: $release" }

if (-not $Unsigned) {
    $certificate = Get-Item -LiteralPath "Cert:\CurrentUser\My\$CertificateThumbprint"
    if (-not $certificate.HasPrivateKey -or $certificate.NotAfter -le (Get-Date) -or
        $certificate.NotBefore -gt (Get-Date) -or $certificate.Subject -eq $certificate.Issuer) {
        throw 'Select a currently valid, CA-issued publisher certificate with a private key.'
    }
    $sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $signTool = Get-ChildItem -LiteralPath $sdk -Directory | Where-Object Name -Match '^\d+\.\d+\.\d+\.\d+$' |
        Sort-Object { [version]$_.Name } -Descending | ForEach-Object { Join-Path $_.FullName 'x64\signtool.exe' } |
        Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if (-not $signTool) { throw 'SignTool is required from the Windows SDK.' }
}
$nsis = Join-Path ${env:ProgramFiles(x86)} 'NSIS\makensis.exe'
if (-not (Test-Path -LiteralPath $nsis -PathType Leaf)) { throw 'Install NSIS 3.08 or later.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -version '[18.0,19.0)' -requires `
    Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.ATL -property installationPath
if (-not $vs) { throw 'Visual Studio 2026 with x86/x64 C++ and ATL is required.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
$payload = Join-Path $release 'payload'
$buildOutput = Join-Path $root 'out\shipping'
$null = New-Item -ItemType Directory -Path $release, $payload

function Sign-Files([string[]]$Files, [string]$Description) {
    & $signTool sign /fd SHA256 /sha1 $CertificateThumbprint /d $Description /tr $timestamp /td SHA256 @Files
    foreach ($file in $Files) {
        & $signTool verify /pa /all /tw $file
        $signature = Get-AuthenticodeSignature -LiteralPath $file
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Thumbprint -ne $CertificateThumbprint -or
            -not $signature.TimeStamperCertificate) {
            throw "No valid timestamped publisher signature: $file"
        }
    }
}

function Assert-Edition([string]$File, [int]$Edition, [string]$Architecture) {
    $stream = [IO.File]::OpenRead($File)
    try {
        $reader = [IO.BinaryReader]::new($stream)
        if ($reader.ReadUInt16() -ne 0x5a4d) { throw "Not a Windows executable: $File" }
        $stream.Position = 0x3c
        $stream.Position = $reader.ReadUInt32()
        $machine = if ($Architecture -eq 'x86') { 0x14c } else { 0x8664 }
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne $machine) {
            throw "Not a $Architecture build: $File"
        }
    } finally { $stream.Dispose() }
    $label = '{0}.{1}' -f [math]::Floor($Edition / 10), ($Edition % 10)
    $version = if ($Edition -eq 30) { $iw30Version } else { "$label.0.0" }
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($File)
    if ($info.FileVersion -ne $version -or $info.ProductVersion -ne $version -or
        $info.FileDescription -ne "ImageWalker $label") {
        throw "Unexpected version resource in $File"
    }
}

Push-Location $root
try {
    foreach ($arch in $architectures) {
        $vcArch = if ($arch -eq 'x64') { 'x64' } else { 'x64_x86' }
        $build = "build\shipping-$arch"
        $output = Join-Path $buildOutput $arch
        # cmd.exe must keep vcvarsall and CMake in the same process.
        & $env:ComSpec /d /c ("call `"$vcvars`" $vcArch >nul && cmake --preset $arch-release -B $build " +
            "-DDD_SIBLINGS=OFF `"-DIW_OUTPUT_DIR:PATH=$output`"")
        if (Select-String -LiteralPath "$build\CMakeCache.txt" -Pattern '^FETCHCONTENT_SOURCE_DIR_.*:PATH=.+$' -Quiet) {
            throw "Remove the dependency source override from the $arch shipping cache."
        }
        & $env:ComSpec /d /c "call `"$vcvars`" $vcArch >nul && cmake --build $build --parallel $Jobs"
        ctest --test-dir $build -L headless --output-on-failure --no-tests=error
    }

    $deps = Join-Path $root 'build\shipping-x64\_deps'
    $commonLicenses = [ordered]@{
        'ImageWalker-MIT.txt' = 'LICENSE'
        'libdesktop-MPL-2.0.txt' = "$deps\libdesktop-src\LICENSE"
        'libfiles-MPL-2.0.txt' = "$deps\libfiles-src\LICENSE"
        'LGPL-2.1.txt' = "$deps\libfiles-src\licences\LGPL-2.1.txt"
        'GIFLIB.txt' = "$deps\giflib-src\COPYING"
        'libjpeg-turbo.txt' = "$deps\libjpeg_turbo-src\LICENSE.md"
        'IJG.txt' = "$deps\libjpeg_turbo-src\README.ijg"
        'libpng.txt' = "$deps\libpng-src\LICENSE"
        'libtiff.txt' = "$deps\libtiff-src\LICENSE.md"
        'libwebp.txt' = "$deps\libwebp-src\COPYING"
        'libwebp-patents.txt' = "$deps\libwebp-src\PATENTS"
        'RapidJSON.txt' = "$deps\rapidjson-src\license.txt"
        'zlib-ng.txt' = "$deps\zlib_ng-src\LICENSE.md"
    }
    $productLicenses = @{
        '3.0' = [ordered]@{
            'libopenmpt-BSD-3-Clause.txt' = "$deps\iw_openmpt_source-src\LICENSE"
            'lib64-MIT.txt' = "$deps\lib64-src\LICENSE"
            'FluentSystemIcons-MIT.txt' = 'src30\Res\FluentSystemIcons-LICENSE.txt'
        }
        'legacy' = [ordered]@{
            'WTL-MS-PL.txt' = 'include\wtl\MS-PL.txt'
            'ColorButton.txt' = 'include\iw\ColorButton.h'
            'RSA-MD5.txt' = 'src23\UtilMd5.cpp'
            'Hunspell-MPL-1.1.txt' = "$deps\hunspell-src\COPYING.MPL"
            'Hunspell-notice.txt' = "$deps\hunspell-src\license.hunspell"
            'MySpell.txt' = "$deps\hunspell-src\license.myspell"
        }
    }

    $pins = (Get-Content -LiteralPath 'cmake\dd-dependencies.json' -Raw | ConvertFrom-Json).dependencies
    $ffmpegSource = $pins.ffmpeg.url
    $ffmpegRevisionMatch = [regex]::Match($ffmpegSource, '/([0-9a-f]{40})\.tar\.gz$')
    if (-not $ffmpegRevisionMatch.Success) { throw "Cannot extract FFmpeg revision from $ffmpegSource." }
    $ffmpegRevision = $ffmpegRevisionMatch.Groups[1].Value
    $ffmpegOptions = Get-Content -LiteralPath 'third-party\configure-ffmpeg.sh' | Where-Object { $_ -match '^\s*--' } |
        ForEach-Object { '  ' + $_.Trim().TrimEnd('\').TrimEnd() }
    $dependencies = @{
        '3.0' = [ordered]@{
            libdesktop = $pins.libdesktop.commit; libfiles = $pins.libfiles.commit; lib64 = $pins.lib64.commit
            libopenmpt = $pins.openmpt.url; ffmpeg = $ffmpegRevision
        }
        'legacy' = [ordered]@{
            libdesktop = $pins.libdesktop.commit; libfiles = $pins.libfiles.commit
            hunspell = Get-Pattern 'third-party\CMakeLists.txt' 'set\(IW_HUNSPELL_VERSION ([\d.]+)\)'
        }
    }

    $exes = foreach ($product in $products) {
        $productPayload = Join-Path $payload $product.Key
        foreach ($arch in $architectures) {
            $destination = Join-Path $productPayload $arch
            $null = New-Item -ItemType Directory -Path $destination
            foreach ($edition in $product.Editions) {
                $binary = Join-Path $buildOutput "$arch\imagewalker$edition.exe"
                Assert-Edition $binary $edition $arch
                Copy-Item -LiteralPath $binary -Destination $destination
                Join-Path $destination "imagewalker$edition.exe"
            }
        }

        $shared = Join-Path $productPayload 'shared'
        $licenses = Join-Path $shared 'Licenses'
        $null = New-Item -ItemType Directory -Path $shared, $licenses
        $names = foreach ($set in $commonLicenses, $productLicenses[$product.Key]) {
            foreach ($name in $set.Keys) {
                Copy-Item -LiteralPath $set[$name] -Destination (Join-Path $licenses $name)
                $name
            }
        }
        if ($product.Key -eq '3.0') {
            $notice = @(
                'ImageWalker 3.0 uses code of FFmpeg (https://ffmpeg.org/), licensed under the GNU Lesser General'
                'Public License 2.1 or later (LGPL-2.1.txt) and statically linked. Its source can be downloaded here:'
                ''
                $ffmpegSource
                ''
                "Revision $ffmpegRevision, configured with no GPL, version-3 or nonfree component:"
                ''
                $ffmpegOptions
                ''
                "ImageWalker's source at tag $($product.Tag), https://github.com/ZacWalk/imagewalker/tree/$($product.Tag),"
                'holds the scripts that fetch, configure and link this FFmpeg, and docs/build.md describes rebuilding'
                'ImageWalker 3.0 with a modified FFmpeg.'
            )
            Set-Content -LiteralPath (Join-Path $licenses 'FFmpeg.txt') -Value $notice -Encoding ascii
            $names = @($names) + 'FFmpeg.txt'
            Copy-Item -LiteralPath 'exe\imagewalker30-tools.json' -Destination $shared
        } else {
            $dictionary = Join-Path $shared 'dic'
            $null = New-Item -ItemType Directory -Path $dictionary
            Copy-Item -LiteralPath 'exe\dic\en_GB.aff', 'exe\dic\en_GB.dic', 'exe\dic\en_US.aff', 'exe\dic\en_US.dic' `
                -Destination $dictionary
        }
        $names | ForEach-Object { 'Delete "$INSTDIR\Licenses\{0}"' -f $_ } |
            Set-Content -LiteralPath (Join-Path $productPayload 'ImageWalkerLicenses.nsh') -Encoding ascii
        Copy-Item -LiteralPath $product.Readme -Destination (Join-Path $shared 'Readme.txt')
    }
    if (-not $Unsigned) { Sign-Files $exes 'ImageWalker' }

    foreach ($product in $products) {
        $productPayload = Join-Path $payload $product.Key
        $shared = Join-Path $productPayload 'shared'
        $productRelease = Join-Path $release $product.Key
        $null = New-Item -ItemType Directory -Path $productRelease
        foreach ($setup in $product.Setups) {
            $nsisArguments = @('/WX', '/INPUTCHARSET', 'UTF8', "/DPRODUCT_ID=$($product.Id)",
                "/DPRODUCT_VERSION=$($product.Numeric)", "/DDISPLAY_VERSION=$($product.Version)",
                "/DPAYLOAD_DIR=$productPayload", "/DRELEASE_DIR=$productRelease")
            if ($setup.Arch) { $nsisArguments += "/DARCH=$($setup.Arch)" }
            if (-not $Unsigned) {
                $nsisArguments += "/DSIGN_TOOL=$signTool", "/DCERTIFICATE=$CertificateThumbprint", "/DTIMESTAMP_URL=$timestamp"
            }
            & $nsis @nsisArguments 'Setup\ImageWalker.nsi'
            if (-not $Unsigned) { Sign-Files @(Join-Path $productRelease $setup.Name) "$($product.Name) Setup" }
        }

        # Each ZIP holds one build: its editions beside the files they share, the readme with them.
        foreach ($zip in $product.Zips) {
            $archive = [IO.Compression.ZipFile]::Open((Join-Path $productRelease $zip.Name), 'Create')
            try {
                foreach ($edition in $product.Editions) {
                    $name = "imagewalker$edition.exe"
                    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                        $archive, (Join-Path $productPayload "$($zip.Arch)\$name"), $name,
                        [IO.Compression.CompressionLevel]::SmallestSize)
                }
                foreach ($file in Get-ChildItem -LiteralPath $shared -Recurse -File) {
                    $name = [IO.Path]::GetRelativePath($shared, $file.FullName).Replace('\', '/')
                    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                        $archive, $file.FullName, $name, [IO.Compression.CompressionLevel]::SmallestSize)
                }
            } finally { $archive.Dispose() }
        }

        $files = [ordered]@{}
        $sums = foreach ($name in @($product.Setups.Name) + @($product.Zips.Name)) {
            $file = Get-Item -LiteralPath (Join-Path $productRelease $name)
            $sha256 = (Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
            $files[$name] = [ordered]@{ bytes = $file.Length; sha256 = $sha256 }
            "$sha256  $name"
        }
        # LF endings, so sha256sum -c reads the file on any system.
        [IO.File]::WriteAllText((Join-Path $productRelease 'SHA256SUMS.txt'), ($sums -join "`n") + "`n")
        [ordered]@{
            schema = 1; product = $product.Key; name = $product.Name; version = $product.Version; tag = $product.Tag
            commit = $commit; signed = -not $Unsigned
            editions = @($product.Editions | ForEach-Object { '{0}.{1}' -f [math]::Floor($_ / 10), ($_ % 10) })
            dependencies = $dependencies[$product.Key]; files = $files
        } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $productRelease 'imagewalker-release.json') -Encoding utf8
        Write-Host "$($product.Name) $($product.Version): $productRelease"
    }
} finally {
    Pop-Location
}
