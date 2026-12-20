$ErrorActionPreference = 'Stop'

$cmd  = if ($args.Count -gt 0) { [string]$args[0] } else { '' }
[string[]]$rest = if ($args.Count -gt 1) { $args[1..($args.Count - 1)] } else { @() }

function Show-Usage([switch]$Stderr) {
    $text = @'
Usage: .\dd.ps1 <command> [args...]   (or: dd <command> [args...])

Commands:
  build         Configure and build Debug and Release
  debug         Configure and build Debug
  release       Configure and build Release
  asan          Configure, build and run ImageWalker 3.0 sanitizer CTest
  test          Build and run CTest for Debug and Release
  test-debug    Build and run CTest for Debug
  test-release  Build and run CTest for Release
  run [app]     Build Release and launch iw30 (or iw10/iw20/iw22/iw23)
  test-app [id] Build Debug and Release and run one app's CTest label (default iw30)
  check-help    Validate help links and strictly rebuild exe/ImageWalker.chm
  package       Run tools/package-release.ps1 with any extra args
  publish       Run tools/publish-release.ps1 with any extra args
  vs            Open this folder in Visual Studio
  clean         Remove Windows build directories
  fmt           Run clang-format on repo sources
  env           Import the MSVC compiler environment into this shell
  help          Show this help
'@
    if ($Stderr) { [Console]::Error.WriteLine($text) } else { Write-Host $text }
}

if (-not $cmd -or $cmd -in @('help', '-h', '--help', '/?')) {
    Show-Usage
    exit 0
}

function Enter-Msvc {
    # Every preset this script builds targets x64, the one 64-bit target CMakeLists.txt accepts: an ARM64 host uses its
    # x64 cross tools, and a shell set up for another target is set up again.
    if ($env:VSCMD_VER -and $env:VSCMD_ARG_TGT_ARCH -eq 'x64' -and (Get-Command cl.exe -ErrorAction SilentlyContinue)) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio installer (vswhere.exe) not found.' }
    $arch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'arm64_x64' } else { 'x64' }
    $reqs = @('Microsoft.VisualStudio.Component.VC.Tools.x86.x64')
    $vsArgs = @('-latest', '-products', '*')
    foreach ($r in $reqs) { $vsArgs += @('-requires', $r) }
    $vsArgs += @('-property', 'installationPath')
    $vs   = @(& $vswhere @vsArgs) | Select-Object -First 1
    if (-not $vs) { throw 'Visual Studio with required C++ build tools not found.' }
    $env:VSCMD_VER = $null
    $env:VSCMD_ARG_TGT_ARCH = $null
    $env:VSCMD_ARG_HOST_ARCH = $null
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
    & $env:ComSpec /d /s /c "`"$vcvars`" $arch >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
        }
    }
    foreach ($tool in @('cl.exe', 'link.exe', 'rc.exe')) {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
            throw "MSVC environment incomplete: $tool not found after vcvarsall.bat."
        }
    }
}

if ($cmd -eq 'env') {
    Enter-Msvc
    return
}

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    if ($Arguments -like '-tool:*' -or $Arguments -contains '--screenshot') { & $Exe @Arguments | Write-Output }
    else { & $Exe @Arguments }
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

function Build-Config([string]$Preset, [string[]]$Extra) {
    Enter-Msvc
    Invoke-Checked cmake @('--preset', $Preset)
    Invoke-Checked cmake (@('--build', '--preset', $Preset) + $Extra)
}

function Get-AppPreset([string]$Preset, [string]$App) {
    if ($App -eq 'iw30') { return $Preset }
    return "$Preset-legacy"
}

function Build-Editions([string]$Preset, [string[]]$Extra) {
    $targetIndex = if ($Extra.Count) {
        [Array]::FindIndex($Extra, [Predicate[string]]{ param($arg) $arg -in @('--target', '-t', '--') })
    } else { -1 }
    if ($targetIndex -lt 0 -or $Extra[$targetIndex] -eq '--') {
        Build-Config $Preset $Extra
        Build-Config "$Preset-legacy" $Extra
        return
    }
    $targets = @{
        $Preset = [System.Collections.Generic.List[string]]::new()
        "$Preset-legacy" = [System.Collections.Generic.List[string]]::new()
    }
    $end = $targetIndex + 1
    while ($end -lt $Extra.Length -and $Extra[$end] -notlike '-*') {
        $target = $Extra[$end++]
        if ($target -in @('all', 'clean', 'help', 'iw_help', 'third_party')) {
            $targets[$Preset].Add($target)
            $targets["$Preset-legacy"].Add($target)
        } elseif ($target -match '^(imagewalker(10|20|22|23)($|[_-])|iw2x_)') {
            $targets["$Preset-legacy"].Add($target)
        } else {
            $targets[$Preset].Add($target)
        }
    }
    if ($end -eq $targetIndex + 1) { throw 'Missing CMake build target after --target or -t.' }
    $options = @(for ($i = 0; $i -lt $Extra.Length; $i++) {
        if ($i -lt $targetIndex -or $i -ge $end) { $Extra[$i] }
    })
    foreach ($tree in $Preset, "$Preset-legacy") {
        if ($targets[$tree].Count) {
            Build-Config $tree (@('--target') + $targets[$tree].ToArray() + $options)
        }
    }
}

function Test-Config([string]$BuildPreset, [string]$TestPreset, [string[]]$Extra) {
    Build-Config $BuildPreset @()
    Invoke-Checked ctest (@('--preset', $TestPreset) + $Extra)
}

function Test-Editions([string]$Preset, [string[]]$Extra) {
    Build-Editions $Preset @()
    $matched = $false
    foreach ($tree in $Preset, "$Preset-legacy") {
        $arguments = @('--preset', $tree) + $Extra
        if ($Extra.Count) {
            $listing = & ctest @arguments --show-only=json-v1
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            if (-not ($listing | Out-String | ConvertFrom-Json).tests.Count) { continue }
        }
        $matched = $true
        Invoke-Checked ctest $arguments
    }
    if (-not $matched) { throw 'No tests matched in either ImageWalker build tree.' }
}

Push-Location $PSScriptRoot
try {
    switch ($cmd) {
        'build'        { Build-Editions 'x64-debug' $rest; Build-Editions 'x64-release' $rest }
        'debug'        { Build-Editions 'x64-debug' $rest }
        'release'      { Build-Editions 'x64-release' $rest }
        'asan'         { Test-Config 'x64-asan' 'x64-asan' (@('-L', 'iw30') + $rest) }
        'test'         { Test-Editions 'x64-debug' $rest; Test-Editions 'x64-release' $rest }
        'test-debug'   { Test-Editions 'x64-debug' $rest }
        'test-release' { Test-Editions 'x64-release' $rest }
        'run'          {
            $app = 'iw30'; [string[]]$appArgs = $rest
            $map = @{ iw10 = 'imagewalker10'; iw20 = 'imagewalker20'; iw22 = 'imagewalker22'; iw23 = 'imagewalker23'; iw30 = 'imagewalker30' }
            if ($rest.Count -gt 0 -and $map.ContainsKey($rest[0])) { $app = $rest[0]; [string[]]$appArgs = @($rest | Select-Object -Skip 1) }
            $target = $map[$app]
            Build-Config (Get-AppPreset 'x64-release' $app) @('--target', $target)
            Invoke-Checked (Join-Path $PSScriptRoot "exe\$target.exe") $appArgs
        }
        'test-app'     {
            $app = 'iw30'; [string[]]$extra = $rest
            if ($rest.Count -gt 0 -and $rest[0] -in @('iw10', 'iw20', 'iw22', 'iw23', 'iw30')) { $app = $rest[0]; [string[]]$extra = @($rest | Select-Object -Skip 1) }
            foreach ($config in 'x64-debug', 'x64-release') {
                $preset = Get-AppPreset $config $app
                Test-Config $preset $preset (@('-L', $app) + $extra)
            }
        }
        'check-help'   {
            Enter-Msvc
            Invoke-Checked cmake @('--preset', 'x64-release')
            Invoke-Checked cmake @('--build', '--preset', 'x64-release', '--target', 'iw_check_help')
        }
        'package'      { Invoke-Checked pwsh (@('-NoProfile', '-File', (Join-Path $PSScriptRoot 'tools\package-release.ps1')) + $rest) }
        'publish'      { Invoke-Checked pwsh (@('-NoProfile', '-File', (Join-Path $PSScriptRoot 'tools\publish-release.ps1')) + $rest) }
        'vs'           {
            if ($rest.Count -gt 0) { throw 'vs does not accept arguments.' }
            $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
            if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio installer (vswhere.exe) not found.' }
            $devenv = & $vswhere -latest -find 'Common7\IDE\devenv.exe'
            if ($LASTEXITCODE -ne 0) { throw "vswhere failed with exit code $LASTEXITCODE." }
            if (-not $devenv) { throw 'Visual Studio IDE not found. Build Tools alone cannot open a folder.' }
            Start-Process -FilePath $devenv -ArgumentList ('"{0}"' -f $PSScriptRoot) -WorkingDirectory $PSScriptRoot
        }
        'clean'        {
            Remove-Item -Recurse -Force -ErrorAction SilentlyContinue -LiteralPath @(
                'build\x64-debug', 'build\x64-release', 'build\x64-debug-legacy', 'build\x64-release-legacy')
        }
        'fmt'          {
            $cf = Get-Command clang-format -ErrorAction SilentlyContinue
            if (-not $cf) { throw 'clang-format not found on PATH.' }
            $files = Get-ChildItem src30 -Recurse -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Extension -in @('.h', '.hpp', '.c', '.cpp', '.mm') } |
                Select-Object -ExpandProperty FullName
            if ($files) { Invoke-Checked $cf.Source (@('-i') + $files) }
        }
        default {
            [Console]::Error.WriteLine("Unknown command: $cmd`n")
            Show-Usage -Stderr
            exit 2
        }
    }
}
finally {
    Pop-Location
}
