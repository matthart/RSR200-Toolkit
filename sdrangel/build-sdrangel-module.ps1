# Builds the RSR200 SoapySDR driver for SDRangel on Windows with Visual Studio.
#
# SDRangel's Windows build brings its own SoapySDR.dll, built with MSVC. Current
# builds use SoapySDR commit 1667b4e (ABI "0.8-3"), older ones SoapySDR 0.7 (ABI "0.7"). A driver only loads if it is built with
# the same compiler against the same ABI, so this script builds that SoapySDR
# commit first, then the driver against it.
#
# Needs: Visual Studio 2022 or its Build Tools with the C++ workload, CMake, Git.
#
# Usage (PowerShell, in this folder):
#   powershell -ExecutionPolicy Bypass -File .\build-sdrangel-module.ps1 [-SdrangelInstall "C:\Program Files\SDRangel"]
#
# -SoapyRef: the SoapySDR tag or commit to build against. Left out, the script reads
#            the ABI from <SdrangelInstall>\SoapySDR.dll: 0.8-3 -> commit 1667b4e,
#            0.7 -> soapy-sdr-0.7.2, 0.8 -> soapy-sdr-0.8.1. Without -SdrangelInstall: 1667b4e.
param(
    [string]$SdrangelInstall = "",
    [string]$SoapyRef = ""
)
$ErrorActionPreference = "Stop"
$abiRefs = @{ "0.7" = "soapy-sdr-0.7.2"; "0.8" = "soapy-sdr-0.8.1"; "0.8-3" = "1667b4e6301d7ad47b340dcdcd6e9969bf57d843" }
$sdrAbi = ""
if ($SdrangelInstall -ne "") {
    # Read the ABI from SDRangel's own SoapySDR.dll. The lib\SoapySDR\modules0.7
    # folder of the installer is a leftover and does not say which SoapySDR it uses.
    $soapyDll = Join-Path $SdrangelInstall "SoapySDR.dll"
    if (Test-Path $soapyDll) {
        $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($soapyDll))
        if ($text.Contains("0.8-3")) { $sdrAbi = "0.8-3" }
        elseif ($text -match '(?<![0-9.])0\.7\.[0-9]') { $sdrAbi = "0.7" }
        elseif ($text -match '(?<![0-9.])0\.8\.[0-9]') { $sdrAbi = "0.8" }
        Write-Host "SDRangel's SoapySDR.dll: ABI '$sdrAbi'"
    } else {
        Write-Warning "$soapyDll not found. Is -SdrangelInstall the folder with sdrangel.exe?"
    }
}
if ($SoapyRef -eq "") {
    if ($sdrAbi -ne "") { $SoapyRef = $abiRefs[$sdrAbi] } else { $SoapyRef = $abiRefs["0.8-3"] }
}
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$work = Join-Path $here "work"
$soapySrc = Join-Path $work "src-soapysdr"
$soapyBuild = Join-Path $work "build-soapysdr"
$soapyPrefix = Join-Path $work "install-soapysdr"
if (-not (Test-Path $work)) { [void][System.IO.Directory]::CreateDirectory($work) }

Write-Host "== SoapySDR at $SoapyRef (MSVC)"
if (-not (Test-Path (Join-Path $soapySrc ".git"))) {
    git clone https://github.com/pothosware/SoapySDR $soapySrc
    if ($LASTEXITCODE -ne 0) { throw "git clone failed" }
}
git -C $soapySrc fetch origin --tags
git -C $soapySrc checkout --force $SoapyRef
if ($LASTEXITCODE -ne 0) { throw "git checkout $SoapyRef failed" }
# Start clean, in case an earlier run used another SoapySDR version.
foreach ($d in @($soapyBuild, $soapyPrefix, (Join-Path $work "build-rsr200"))) {
    if (Test-Path $d) { Remove-Item -Recurse -Force $d }
}
cmake -S $soapySrc -B $soapyBuild -A x64 "-DCMAKE_INSTALL_PREFIX=$soapyPrefix" -DENABLE_PYTHON=OFF -DENABLE_PYTHON3=OFF -DENABLE_TESTS=OFF -DENABLE_DOCS=OFF -DENABLE_APPS=ON -DENABLE_LUAJIT=OFF -DENABLE_CSHARP=OFF "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"
if ($LASTEXITCODE -ne 0) { throw "SoapySDR configure failed" }
cmake --build $soapyBuild --config Release
if ($LASTEXITCODE -ne 0) { throw "SoapySDR build failed" }
cmake --install $soapyBuild --config Release
if ($LASTEXITCODE -ne 0) { throw "SoapySDR install failed" }

Write-Host "== RSR200 driver"
$build = Join-Path $work "build-rsr200"
# SoapySDR installs its CMake files to <prefix>\cmake on Windows. Point at them
# exactly, so CMake cannot pick another SoapySDR (for example PothosSDR's).
$soapyCmake = "$soapyPrefix\cmake"
if (-not (Test-Path "$soapyCmake\SoapySDRConfig.cmake")) { $soapyCmake = "$soapyPrefix\share\cmake\SoapySDR" }
if (-not (Test-Path "$soapyCmake\SoapySDRConfig.cmake")) { throw "SoapySDRConfig.cmake not found under $soapyPrefix" }
cmake -S $root -B $build -A x64 "-DSoapySDR_DIR=$soapyCmake" "-DCMAKE_PREFIX_PATH=$soapyPrefix" "-DRSR200_EXPECT_SOAPY_DIR=$soapyPrefix" -DRSR200_BUILD_TESTS=ON "-DRSR200_MODULE_NAME=rsr200_sdrangel" "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"
if ($LASTEXITCODE -ne 0) { throw "driver configure failed" }
cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw "driver build failed" }

$env:PATH = "$soapyPrefix\bin;$env:PATH"
# Put the SoapySDR.dll just built next to the test, so Windows does not load
# another SoapySDR.dll from System32 or PATH.
$testExe = Get-ChildItem -Recurse -Path $build -Filter "test_rsr200.exe" | Select-Object -First 1
if ($testExe) { Copy-Item "$soapyPrefix\bin\SoapySDR.dll" $testExe.DirectoryName -Force }
ctest --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "tests failed" }

$dll = Get-ChildItem -Recurse -Path $build -Filter "rsr200_sdrangel.dll" | Where-Object { $_.FullName -match "Release" } | Select-Object -First 1
if (-not $dll) { throw "rsr200_sdrangel.dll not found in $build" }
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Copy-Item $dll.FullName $out
$abi = (Select-String -Path "$soapyPrefix\include\SoapySDR\Version.h" -Pattern 'SOAPY_SDR_ABI_VERSION "([^"]+)"').Matches[0].Groups[1].Value
Write-Host "Built $out\rsr200_sdrangel.dll for SoapySDR ABI $abi"

if ($SdrangelInstall -ne "") {
    if ($sdrAbi -ne "" -and $sdrAbi -ne $abi) {
        Write-Warning "SDRangel's SoapySDR has ABI $sdrAbi but the driver was built for $abi. It will not load: run again without -SoapyRef."
    }
    $mods = Join-Path $SdrangelInstall "lib\SoapySDR\modules$abi"
    try {
        if (-not (Test-Path $mods)) { [void][System.IO.Directory]::CreateDirectory($mods) }
        # The same driver under its old name would register "rsr200" twice.
        $old = Join-Path $mods "rsr200Support.dll"
        if (Test-Path $old) { Remove-Item -Force $old; Write-Host "Removed the old $old" }
        Copy-Item $dll.FullName $mods -Force
        Write-Host "Copied to $mods"
    } catch {
        throw "Windows refused to write to $mods ($_). Is SDRangel still running? Otherwise run build-all.cmd as administrator, or copy $out\rsr200_sdrangel.dll there yourself."
    }
    Write-Host "Start SDRangel with: sdrangel.exe --soapy"
}
