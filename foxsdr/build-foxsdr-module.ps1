# Builds the RSR200 SoapySDR driver for FoxSDR on Windows with Visual Studio.
#
# FoxSDR brings its own SoapySDR.dll from vcpkg, built with MSVC. A driver only
# loads if it is built with the same compiler against the same SoapySDR ABI, so
# this script reads the ABI from FoxSDR's SoapySDR.dll, builds that SoapySDR
# version first and then the driver against it.
#
# FoxSDR finds extra SoapySDR modules through SOAPY_SDR_PLUGIN_PATH. The script
# copies the driver to %LOCALAPPDATA%\SoapyRSR200\modules<ABI> and adds that
# folder to your user's SOAPY_SDR_PLUGIN_PATH. It also creates the settings
# file %APPDATA%\SoapyRSR200\rsr200.conf if there is none, because FoxSDR shows
# no driver settings (see the README).
#
# Needs: Visual Studio 2022 or its Build Tools with the C++ workload, CMake, Git.
#
# Usage (PowerShell, in this folder):
#   powershell -ExecutionPolicy Bypass -File .\build-foxsdr-module.ps1 [-FoxsdrInstall "C:\Program Files\FoxSDR"]
#
# -SoapyRef:      the SoapySDR tag or commit to build against. Left out, it follows
#                 the ABI of <FoxsdrInstall>\SoapySDR.dll: 0.9 -> soapy-sdr-0.9.0,
#                 0.8 -> soapy-sdr-0.8.1, 0.8-3 -> commit 1667b4e.
# -FtdiDll:       full path of the x64 FTD3XXWU.dll, written into a new settings
#                 file as ftdi_dll (FoxSDR's folder is write-protected).
# -NoPluginPath:  do not change SOAPY_SDR_PLUGIN_PATH; only build.
# -SettingsFolder: folder for the module (modules<ABI>) and rsr200.conf, e.g.
#                 C:\radio\RSR200_CONFIG. Default: %LOCALAPPDATA%\SoapyRSR200 for the
#                 module and %APPDATA%\SoapyRSR200\rsr200.conf.
param(
    [string]$FoxsdrInstall = "$env:ProgramFiles\FoxSDR",
    [string]$SoapyRef = "",
    [string]$FtdiDll = "",
    [string]$SettingsFolder = "",
    [switch]$NoPluginPath
)
$ErrorActionPreference = "Stop"
$abiRefs = @{ "0.8" = "soapy-sdr-0.8.1"; "0.8-3" = "1667b4e6301d7ad47b340dcdcd6e9969bf57d843"; "0.9" = "soapy-sdr-0.9.0" }

$appAbi = ""
$soapyDll = Join-Path $FoxsdrInstall "SoapySDR.dll"
if (Test-Path $soapyDll) {
    $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($soapyDll))
    if ($text.Contains("0.8-3")) { $appAbi = "0.8-3" }
    elseif ($text -match '(?<![0-9.])0\.9\.[0-9]') { $appAbi = "0.9" }
    elseif ($text -match '(?<![0-9.])0\.8\.[0-9]') { $appAbi = "0.8" }
    Write-Host "FoxSDR's SoapySDR.dll: ABI '$appAbi'"
} else {
    Write-Warning "$soapyDll not found. Is -FoxsdrInstall the folder with cascade.exe? Building for SoapySDR 0.9."
}
if ($SoapyRef -eq "") {
    if ($appAbi -ne "") { $SoapyRef = $abiRefs[$appAbi] } else { $SoapyRef = $abiRefs["0.9"] }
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
cmake -S $root -B $build -A x64 "-DSoapySDR_DIR=$soapyCmake" "-DCMAKE_PREFIX_PATH=$soapyPrefix" "-DRSR200_EXPECT_SOAPY_DIR=$soapyPrefix" -DRSR200_BUILD_TESTS=ON "-DRSR200_MODULE_NAME=rsr200_foxsdr" "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"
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

$dll = Get-ChildItem -Recurse -Path $build -Filter "rsr200_foxsdr.dll" | Where-Object { $_.FullName -match "Release" } | Select-Object -First 1
if (-not $dll) { throw "rsr200_foxsdr.dll not found in $build" }
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Copy-Item $dll.FullName $out
$abi = (Select-String -Path "$soapyPrefix\include\SoapySDR\Version.h" -Pattern 'SOAPY_SDR_ABI_VERSION "([^"]+)"').Matches[0].Groups[1].Value
Write-Host "Built $out\rsr200_foxsdr.dll for SoapySDR ABI $abi"
if ($appAbi -ne "" -and $appAbi -ne $abi) {
    Write-Warning "FoxSDR's SoapySDR has ABI $appAbi but the driver was built for $abi. It will not load: run again without -SoapyRef."
}

if (-not $NoPluginPath) {
    $defaultMods = Join-Path $env:LOCALAPPDATA "SoapyRSR200\modules$abi"
    $mods = $defaultMods
    if ($SettingsFolder -ne "") { $mods = Join-Path $SettingsFolder "modules$abi" }
    if (-not (Test-Path $mods)) { [void][System.IO.Directory]::CreateDirectory($mods) }
    # The same driver under its old name would register "rsr200" twice.
    $old = Join-Path $mods "rsr200Support.dll"
    if (Test-Path $old) { Remove-Item -Force $old; Write-Host "Removed the old $old" }
    Copy-Item $dll.FullName $mods -Force
    Write-Host "Copied to $mods"
    $current = [Environment]::GetEnvironmentVariable("SOAPY_SDR_PLUGIN_PATH", "User")
    $parts = @()
    if ($current) { $parts = @($current.Split(";") | Where-Object { $_ -ne "" }) }
    # Earlier installs in another folder (the default one or an older settings
    # folder) would register "rsr200" twice: take them out.
    $stale = @($parts | Where-Object { $_ -ne $mods -and ($_ -eq $defaultMods -or (Test-Path (Join-Path $_ "rsr200_foxsdr.dll"))) })
    foreach ($p in $stale) {
        Get-ChildItem $p -Filter "rsr200*.dll" -ErrorAction SilentlyContinue | Remove-Item -Force
        Write-Host "Removed the old driver folder $p from SOAPY_SDR_PLUGIN_PATH"
    }
    if ($stale.Count -gt 0) {
        $parts = @($parts | Where-Object { $stale -notcontains $_ })
        [Environment]::SetEnvironmentVariable("SOAPY_SDR_PLUGIN_PATH", ($parts -join ";"), "User")
    }
    if ($parts -notcontains $mods) {
        [Environment]::SetEnvironmentVariable("SOAPY_SDR_PLUGIN_PATH", (($parts + $mods) -join ";"), "User")
        Write-Host "Added $mods to your user's SOAPY_SDR_PLUGIN_PATH"
    }
}

# A settings file to start from, because FoxSDR shows no driver settings.
if ($SettingsFolder -ne "") {
    & (Join-Path $root "tools\setup-settings.ps1") -Folder $SettingsFolder -FtdiDll $FtdiDll
} else {
    $confDir = Join-Path $env:APPDATA "SoapyRSR200"
    $conf = Join-Path $confDir "rsr200.conf"
    if (-not (Test-Path $conf)) {
        if (-not (Test-Path $confDir)) { [void][System.IO.Directory]::CreateDirectory($confDir) }
        $text = Get-Content -Raw (Join-Path $root "rsr200.conf.example")
        if ($FtdiDll -ne "") { $text = $text.Replace("# ftdi_dll = C:\path\to\FTD3XXWU.dll", "ftdi_dll = $FtdiDll") }
        Set-Content -Encoding ASCII -NoNewline -Path $conf -Value $text
        Write-Host "Created $conf"
    } else {
        Write-Host "Settings file: $conf"
    }
}
Write-Host "Close FoxSDR completely and start it again, so it sees SOAPY_SDR_PLUGIN_PATH."
