param(
    [ValidateSet("all", "x64", "arm64")]
    [string]$Architecture = "all"
)

$ErrorActionPreference = 'Stop'

$Organization = "moonlight-stream"
$PrebuiltRepo = "moonlight-qt-deps"
$TargetDir = Join-Path $PSScriptRoot "libs\windows"
$Architectures = if ($Architecture -eq "all") { "x64", "arm64" } else { $Architecture }
$PlatformNames = @{ x64 = "x64"; arm64 = "ARM64" }
$Tag = "v19"
$PyrowaveRepository = "https://github.com/AlkaidLab/pyrowave.git"
$PyrowaveRevision = "cc91cbf6363721d19d135d05ca8e3d8665ea6afd"

New-Item -ItemType Directory -Force -Path $TargetDir | Out-Null
if ($Architecture -eq "all") {
    Write-Host "Cleaning target directory..." -ForegroundColor Cyan
    Remove-Item -Path "$TargetDir\*" -Recurse -Force
} else {
    # A single-architecture refresh shares common headers with the other target.
    foreach ($Directory in "include", "lib") {
        $ArchDir = Join-Path $TargetDir "$Directory\$Architecture"
        if (Test-Path -LiteralPath $ArchDir) {
            Remove-Item -LiteralPath $ArchDir -Recurse -Force
        }
    }
}

foreach ($Arch in $Architectures) {
    $AssetName = "windows-$($PlatformNames[$Arch]).zip"
    $Url = "https://github.com/$Organization/$PrebuiltRepo/releases/download/$Tag/$AssetName"
    $ArchivePath = Join-Path $env:TEMP $AssetName

    Write-Host "Downloading $AssetName..." -ForegroundColor Cyan
    curl.exe -s -L -f -o "$ArchivePath" "$Url"
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    Write-Host "Extracting $AssetName..." -ForegroundColor Cyan
    Expand-Archive -Path $ArchivePath -DestinationPath $TargetDir -Force
    Remove-Item $ArchivePath
}

# Keep nested Granite submodule paths short without deleting another build's files.
$PyrowaveTempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { $env:TEMP }
$PyrowaveWorkRoot = Join-Path $PyrowaveTempRoot ("pw-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Path $PyrowaveWorkRoot | Out-Null
$PyrowaveSource = Join-Path $PyrowaveWorkRoot "src"
$PyrowaveBuildRoot = Join-Path $PyrowaveWorkRoot "build"
$PyrowaveInstallRoot = Join-Path $PyrowaveWorkRoot "install"

Write-Host "Cloning pinned PyroWave runtime..." -ForegroundColor Cyan
git -c core.longpaths=true clone --no-checkout $PyrowaveRepository $PyrowaveSource
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
git -c core.longpaths=true -C $PyrowaveSource checkout --detach $PyrowaveRevision
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
git -c core.longpaths=true -C $PyrowaveSource submodule update --init --recursive
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# MSVC ARM64 uses Granite's scalar math paths, which are incomplete in this pin.
$GraniteSource = Join-Path $PyrowaveSource "third_party\Granite"
$GranitePatch = Join-Path $PSScriptRoot "scripts\pyrowave-granite-msvc-arm64.patch"
git -C $GraniteSource apply $GranitePatch
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

foreach ($Arch in $Architectures) {
    $BuildDir = Join-Path $PyrowaveBuildRoot $Arch
    $InstallDir = Join-Path $PyrowaveInstallRoot $Arch
    cmake -S $PyrowaveSource -B $BuildDir -G "Visual Studio 17 2022" -A $PlatformNames[$Arch] `
        "-DCMAKE_INSTALL_PREFIX=$InstallDir" -DCMAKE_BUILD_TYPE=Release `
        -DPYROWAVE_BUILD_SHARED=ON -DPYROWAVE_BUILD_TESTS=OFF -DPYROWAVE_INSTALL=ON
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    cmake --build $BuildDir --config Release --target INSTALL
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $IncludeDir = Join-Path $TargetDir "include\$Arch\pyrowave"
    $LibraryDir = Join-Path $TargetDir "lib\$Arch"
    New-Item -ItemType Directory -Force -Path $IncludeDir, $LibraryDir | Out-Null
    Copy-Item (Join-Path $InstallDir "include\pyrowave\pyrowave.h") $IncludeDir -Force

    $ImportLibrary = Get-ChildItem -Path $InstallDir -Recurse -Filter "*pyrowave-shared*.lib" | Select-Object -First 1
    $RuntimeDll = Get-ChildItem -Path $InstallDir -Recurse -Filter "*pyrowave-shared*.dll" | Select-Object -First 1
    if ($null -eq $ImportLibrary -or $null -eq $RuntimeDll) {
        throw "PyroWave $Arch install did not produce the shared import library and DLL"
    }
    Copy-Item $ImportLibrary.FullName (Join-Path $LibraryDir "pyrowave-shared.lib") -Force
    # The import library embeds this versioned DLL name; renaming it breaks loading.
    Copy-Item $RuntimeDll.FullName (Join-Path $LibraryDir $RuntimeDll.Name) -Force
}

try {
    Remove-Item -LiteralPath $PyrowaveWorkRoot -Recurse -Force
} catch {
    # Older PowerShell versions may not remove every long submodule path.
    Write-Warning "Unable to remove PyroWave build directory '$PyrowaveWorkRoot': $($_.Exception.Message)"
}

Write-Host "Dependencies successfully deployed" -ForegroundColor Green
