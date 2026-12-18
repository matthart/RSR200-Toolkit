# Builds the RSR200 source module for SDR++ on Windows with Visual Studio.
#
# Needs: Visual Studio 2019 or 2022 with "Desktop development with C++",
#        CMake, Git, vcpkg, and PothosSDR installed in C:\Program Files\PothosSDR
#        (SDR++ takes volk from there). See README.md, "SDR++".
#
# Usage (PowerShell, in this folder):
#   .\build-sdrpp-module.ps1 -Vcpkg C:\vcpkg [-SdrppRef <tag or commit>] [-SdrppInstall "C:\radio\sdrpp"]
#
# -SdrppRef should be the SDR++ version you run (a module must be built from the
# same SDR++ source as the sdrpp_core.dll it is loaded into). Default: master.
# -SdrppInstall: copies the built module into that SDR++ folder's modules\.
param(
    [Parameter(Mandatory = $true)][string]$Vcpkg,
    [string]$SdrppRef = "master",
    [string]$SdrppInstall = ""
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here            # the SoapyRSR200 folder
$work = Join-Path $here "work"
$src = Join-Path $work "SDRPlusPlus"

if (-not (Test-Path "C:\Program Files\PothosSDR\include\volk\volk.h")) {
    throw "PothosSDR not found in C:\Program Files\PothosSDR (SDR++ needs its volk). Install it from https://downloads.myriadrf.org/builds/PothosSDR/"
}
$vcpkgExe = Join-Path $Vcpkg "vcpkg.exe"
if (-not (Test-Path $vcpkgExe)) { throw "vcpkg.exe not found in $Vcpkg" }

Write-Host "== vcpkg: fftw3, glfw3, zstd"
& $vcpkgExe install fftw3:x64-windows glfw3:x64-windows zstd:x64-windows
if ($LASTEXITCODE -ne 0) { throw "vcpkg install failed" }

Write-Host "== SDR++ source at $SdrppRef"
if (-not (Test-Path $work)) { [void][System.IO.Directory]::CreateDirectory($work) }
if (-not (Test-Path $src)) {
    git clone https://github.com/AlexandreRouma/SDRPlusPlus $src
    if ($LASTEXITCODE -ne 0) { throw "git clone failed" }
}
git -C $src fetch --tags origin
git -C $src checkout --force $SdrppRef
if ($LASTEXITCODE -ne 0) { throw "git checkout $SdrppRef failed" }
git -C $src reset --hard   # undo the CMakeLists.txt change of an earlier run

Write-Host "== Adding rsr200_source"
$mod = Join-Path $src "source_modules\rsr200_source"
if (Test-Path $mod) { Remove-Item -Recurse -Force $mod }
Copy-Item -Recurse (Join-Path $here "rsr200_source") $mod
$common = Join-Path $mod "common"
if (-not (Test-Path $common)) { [void][System.IO.Directory]::CreateDirectory($common) }
foreach ($f in "Receiver.hpp", "Receiver.cpp", "UsbTransport.cpp", "LanTransport.cpp", "Transport.hpp", "FTD3XXLoader.hpp", "FTD3XXLoader.cpp", "RSR200Protocol.hpp", "Version.hpp",
             "ControlServer.hpp", "ControlServer.cpp", "ConfigFile.hpp", "ConfigFile.cpp", "PanelPage.hpp") {
    Copy-Item (Join-Path $root "src\$f") $common
}
# The control panel page, built into the module (cmake/RSR200Panel.cmake looks for ../panel/index.html)
foreach ($d in "cmake", "panel") { [void][System.IO.Directory]::CreateDirectory((Join-Path $mod $d)) }
Copy-Item (Join-Path $root "cmake\RSR200Panel.cmake"), (Join-Path $root "cmake\EmbedPanel.cmake") (Join-Path $mod "cmake")
Copy-Item (Join-Path $root "panel\index.html") (Join-Path $mod "panel")

$cm = Join-Path $src "CMakeLists.txt"
$text = Get-Content -Raw $cm
if ($text -notmatch "OPT_BUILD_RSR200_SOURCE") {
    $text = $text -replace '(?m)^option\(OPT_BUILD_RTL_SDR_SOURCE', "option(OPT_BUILD_RSR200_SOURCE `"Build Reuter RSR200 Source Module`" ON)`noption(OPT_BUILD_RTL_SDR_SOURCE"
    $text = $text -replace '(?m)^if \(OPT_BUILD_RTL_SDR_SOURCE\)', "if (OPT_BUILD_RSR200_SOURCE)`nadd_subdirectory(`"source_modules/rsr200_source`")`nendif (OPT_BUILD_RSR200_SOURCE)`n`nif (OPT_BUILD_RTL_SDR_SOURCE)"
    Set-Content -NoNewline -Path $cm -Value $text
}

Write-Host "== Configure (only the core and rsr200_source)"
$off = @()
foreach ($m in [regex]::Matches($text, 'option\((OPT_BUILD_[A-Z0-9_]+)')) {
    $name = $m.Groups[1].Value
    if ($name -ne "OPT_BUILD_RSR200_SOURCE") { $off += "-D$name=OFF" }
}
$build = Join-Path $work "build"
cmake -S $src -B $build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" @off -DOPT_BUILD_RSR200_SOURCE=ON
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

Write-Host "== Build"
cmake --build $build --config Release --target rsr200_source
if ($LASTEXITCODE -ne 0) { throw "build failed" }

$dll = Join-Path $build "source_modules\rsr200_source\Release\rsr200_sdrpp.dll"
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Copy-Item $dll $out
Write-Host "Built $out\rsr200_sdrpp.dll"

if ($SdrppInstall -ne "") {
    $mods = Join-Path $SdrppInstall "modules"
    # Up to version 1.0.0 the module file was rsr200_source.dll. Both at once
    # would load the same module twice.
    $old = Join-Path $mods "rsr200_source.dll"
    if (Test-Path $old) { Remove-Item -Force $old; Write-Host "Removed the old $old" }
    Copy-Item $dll $mods -Force
    Write-Host "Copied to $mods"
    # A module added in SDR++'s Module manager is listed by its path in config.json.
    $cfg = Join-Path $SdrppInstall "config.json"
    if (Test-Path $cfg) {
        $json = Get-Content -Raw $cfg
        if ($json.Contains("rsr200_source.dll")) {
            Copy-Item $cfg "$cfg.bak" -Force
            Set-Content -NoNewline -Path $cfg -Value $json.Replace("rsr200_source.dll", "rsr200_sdrpp.dll")
            Write-Host "Updated $cfg (backup: config.json.bak)"
        }
    }
}
