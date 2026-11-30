$ErrorActionPreference = 'Stop'

$Organization = "moonlight-stream"
$PrebuiltRepo = "moonlight-qt-deps"
$TargetDir = Join-Path $PSScriptRoot "libs\windows"
$Assets = @("windows-x64.zip", "windows-ARM64.zip")
$Tag = "v19"
$PyrowaveRepository = "https://github.com/AlkaidLab/pyrowave.git"
$PyrowaveRevision = "cc91cbf6363721d19d135d05ca8e3d8665ea6afd"

if (Test-Path $TargetDir) {
    Write-Host "Cleaning target directory..." -ForegroundColor Cyan
    Remove-Item -Path "$TargetDir\*" -Recurse -Force
} else {
    New-Item -ItemType Directory -Path $TargetDir | Out-Null
}

foreach ($AssetName in $Assets) {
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

$PyrowaveSource = Join-Path $env:TEMP "pyrowave-$PyrowaveRevision"
$PyrowaveBuildRoot = Join-Path $env:TEMP "pyrowave-build-$PyrowaveRevision"
$PyrowaveInstallRoot = Join-Path $env:TEMP "pyrowave-install-$PyrowaveRevision"
foreach ($Path in @($PyrowaveSource, $PyrowaveBuildRoot, $PyrowaveInstallRoot)) {
    if (Test-Path $Path) {
        Remove-Item -Path $Path -Recurse -Force
    }
}

Write-Host "Cloning pinned PyroWave runtime..." -ForegroundColor Cyan
git clone --recurse-submodules $PyrowaveRepository $PyrowaveSource
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
git -C $PyrowaveSource checkout --detach $PyrowaveRevision
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
git -C $PyrowaveSource submodule update --init --recursive
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

foreach ($Architecture in @(@{ Name = "x64"; CMake = "x64" }, @{ Name = "arm64"; CMake = "ARM64" })) {
    $BuildDir = Join-Path $PyrowaveBuildRoot $Architecture.Name
    $InstallDir = Join-Path $PyrowaveInstallRoot $Architecture.Name
    cmake -S $PyrowaveSource -B $BuildDir -G "Visual Studio 17 2022" -A $Architecture.CMake `
        -DCMAKE_INSTALL_PREFIX=$InstallDir -DCMAKE_BUILD_TYPE=Release `
        -DPYROWAVE_BUILD_SHARED=ON -DPYROWAVE_BUILD_TESTS=OFF -DPYROWAVE_INSTALL=ON
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    cmake --build $BuildDir --config Release --target INSTALL
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $IncludeDir = Join-Path $TargetDir "include\$($Architecture.Name)\pyrowave"
    $LibraryDir = Join-Path $TargetDir "lib\$($Architecture.Name)"
    New-Item -ItemType Directory -Force -Path $IncludeDir, $LibraryDir | Out-Null
    Copy-Item (Join-Path $InstallDir "include\pyrowave\pyrowave.h") $IncludeDir -Force

    $ImportLibrary = Get-ChildItem -Path $InstallDir -Recurse -Filter "*pyrowave-shared*.lib" | Select-Object -First 1
    $RuntimeDll = Get-ChildItem -Path $InstallDir -Recurse -Filter "*pyrowave-shared*.dll" | Select-Object -First 1
    if ($null -eq $ImportLibrary -or $null -eq $RuntimeDll) {
        throw "PyroWave $($Architecture.Name) install did not produce the shared import library and DLL"
    }
    Copy-Item $ImportLibrary.FullName (Join-Path $LibraryDir "pyrowave-shared.lib") -Force
    Copy-Item $RuntimeDll.FullName (Join-Path $LibraryDir "pyrowave-shared.dll") -Force
}

Write-Host "Dependencies successfully deployed" -ForegroundColor Green
