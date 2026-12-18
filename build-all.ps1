# Builds and installs the RSR200 driver for every program you use, in one go:
# OnAir-SDR (MSYS2 UCRT64), SDRangel, FoxSDR and SDR++ (Visual Studio), and
# rsr200_server.exe, the rtl_tcp server for welle.io, and rsr200_control.exe, the
# control panel (into <Root>\bin, see below).
#
# The folders come from build-all.json next to this script (copy
# build-all.example.json and edit it). A program whose folder is empty or
# missing is skipped. Double-click build-all.cmd, or in PowerShell:
#   powershell -ExecutionPolicy Bypass -File .\build-all.ps1 [-Config my.json] [-Only onair,sdrpp]
#
# Close the programs before you run it: Windows cannot replace a DLL that is in use.
#
# Needs what the single builds need: MSYS2 for OnAir, Visual Studio 2022 (or
# its Build Tools) with the C++ workload, CMake and Git for the others, vcpkg
# and PothosSDR for SDR++. See README.md.
#
# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Config = "",
    [string[]]$Only = @()
)
$ErrorActionPreference = "Stop"
# -Only onair,sdrpp (names: onair, sdrangel, foxsdr, sdrpp, server, control) arrives as one string through powershell -File.
$Only = @($Only | ForEach-Object { $_ -split "," } | ForEach-Object { $_.Trim().ToLower() } | Where-Object { $_ -ne "" } |
    ForEach-Object { if ($_ -eq "rtltcp") { "server" } elseif ($_ -eq "panel") { "control" } else { $_ } })
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
if ($Config -eq "") { $Config = Join-Path $root "build-all.json" }
if (-not (Test-Path $Config)) {
    $example = Join-Path $root "build-all.example.json"
    Copy-Item $example $Config
    Write-Host "Created $Config from build-all.example.json."
    Write-Host "Enter your folders there (leave a program empty to skip it), then run this again."
    exit 1
}
$cfg = Get-Content -Raw $Config | ConvertFrom-Json
function Get-Setting([string]$name, [string]$default = "") {
    $p = $cfg.PSObject.Properties[$name]
    if ($p -and $p.Value) { return [string]$p.Value }
    return $default
}
function Wanted([string]$name) { return ($Only.Count -eq 0) -or ($Only -contains $name) }

# One folder for everything of the RSR200 that is not inside a program's folder:
#   <Root>\bin      rsr200_server.exe, rsr200_control.exe, FTD3XXWU.dll, start-*.cmd
#   <Root>\config   rsr200.conf
#   <Root>\modules  the FoxSDR driver, one folder per SoapySDR ABI
# Up to now that was one flat folder ("Settings", e.g. C:\radio\RSR200_CONFIG):
# it is moved once, and build-all.json gets "Root" instead.
$rsrRoot = Get-Setting "Root"
$oldFolder = Get-Setting "Settings"
if (-not $rsrRoot) {
    $rsrRoot = if ($oldFolder) { Join-Path (Split-Path -Parent $oldFolder) "RSR200" } else { "C:\radio\RSR200" }
    $newCfg = [ordered]@{ Root = $rsrRoot }
    foreach ($p in $cfg.PSObject.Properties) {
        if ($p.Name -in "Settings", "RtlTcp", "Panel") { continue }
        if ($p.Name -eq "FtdiDll" -and $oldFolder -and ([string]$p.Value).StartsWith($oldFolder, [StringComparison]::OrdinalIgnoreCase)) { continue }
        $newCfg[$p.Name] = $p.Value
    }
    Copy-Item $Config "$Config.bak" -Force
    $newCfg | ConvertTo-Json | Set-Content -Encoding ASCII $Config
    $cfg = Get-Content -Raw $Config | ConvertFrom-Json
    Write-Host "build-all.json now has Root = $rsrRoot (the old file is build-all.json.bak)." -ForegroundColor Cyan
}
if ($oldFolder -and (Test-Path $oldFolder) -and
    ([System.IO.Path]::GetFullPath($oldFolder).TrimEnd('\') -ne [System.IO.Path]::GetFullPath($rsrRoot).TrimEnd('\'))) {
    & (Join-Path $root "tools\migrate-install.ps1") -Old $oldFolder -Rsr200Root $rsrRoot
    if ($Only.Count -gt 0) {
        Write-Host "The folders moved: run build-all once without -Only, so every starter and shortcut points to $rsrRoot." -ForegroundColor Yellow
    }
}
$bin = Join-Path $rsrRoot "bin"
$configDir = Join-Path $rsrRoot "config"
foreach ($d in $bin, $configDir, (Join-Path $rsrRoot "modules")) {
    if (-not (Test-Path $d)) { [void][System.IO.Directory]::CreateDirectory($d) }
}

# FTDI's FTD3XXWU.dll (64 bit) cannot come with this project: FTDI's licence
# does not allow passing it on, so you download it yourself. Without it
# nothing can open the RSR200, so the script stops here before building.
$ftdiDll = Get-Setting "FtdiDll" (Join-Path $bin "FTD3XXWU.dll")
$ftdiMissing = [bool]($ftdiDll -and -not (Test-Path $ftdiDll))
function Show-FtdiNote {
    Write-Host ""
    Write-Host "ERROR: FTD3XXWU.dll is missing" -ForegroundColor Red
    Write-Host "Not found: $ftdiDll" -ForegroundColor Yellow
    Write-Host "This file is FTDI's USB library and has to be provided by you (it cannot be" -ForegroundColor Yellow
    Write-Host "included here). Without it no program can open the RSR200." -ForegroundColor Yellow
    Write-Host "  1. Download the D3XX driver package for Windows from" -ForegroundColor Yellow
    Write-Host "     https://ftdichip.com/drivers/d3xx-drivers/" -ForegroundColor Yellow
    Write-Host "  2. Unpack it and copy FTD3XXWU.dll from its x64 folder to" -ForegroundColor Yellow
    Write-Host "     $ftdiDll" -ForegroundColor Yellow
    Write-Host "     (the 64-bit one; the FTD3XXWU.dll next to HDSDR / Reuter's ExtIO is 32 bit)." -ForegroundColor Yellow
    Write-Host "  3. Run build-all again." -ForegroundColor Yellow
    Write-Host "(Another place: set FtdiDll in build-all.json to the file's full path.)" -ForegroundColor Yellow
    Write-Host ""
}
if ($ftdiMissing) {
    Show-FtdiNote
    Write-Host "Nothing was built." -ForegroundColor Red
    exit 1
}
$ftdiForSteps = $ftdiDll

$results = [ordered]@{}
function Run-Step([string]$name, [scriptblock]$body) {
    Write-Host ""
    Write-Host "######## $name ########" -ForegroundColor Cyan
    try {
        & $body
        $script:results[$name] = "OK"
    } catch {
        Write-Host "$name failed: $_" -ForegroundColor Red
        $script:results[$name] = "FAILED: $_"
    }
}

# --- Settings file: <Root>\config\rsr200.conf ---
Run-Step "Settings" {
    & (Join-Path $root "tools\setup-settings.ps1") -Folder $configDir -FtdiDll $ftdiForSteps
}

# --- OnAir-SDR: MinGW (MSYS2 UCRT64) against SoapySDR 0.8, as OnAir's own build ---
$onair = Get-Setting "OnAir"
if ($onair -and (Wanted "onair")) {
    Run-Step "OnAir" {
        $msys = Get-Setting "Msys2" "C:\msys64"
        $bash = Join-Path $msys "usr\bin\bash.exe"
        if (-not (Test-Path $bash)) { throw "MSYS2 not found in $msys (setting Msys2). Install it from https://www.msys2.org" }
        if (-not (Test-Path (Join-Path $onair "lib\SoapySDR"))) { throw "$onair\lib\SoapySDR not found. Is OnAir the folder of OnAir.exe?" }
        $posix = & (Join-Path $msys "usr\bin\cygpath.exe") -u $root
        $env:MSYSTEM = "UCRT64"
        $env:CHERE_INVOKING = "1"
        & $bash -lc "cd '$posix' && ./build-msys2.sh"
        if ($LASTEXITCODE -ne 0) { throw "build-msys2.sh failed" }
        $mods = Join-Path $onair "lib\SoapySDR\modules0.8"
        if (-not (Test-Path $mods)) { [void][System.IO.Directory]::CreateDirectory($mods) }
        $old = Join-Path $mods "librsr200Support.dll"
        if (Test-Path $old) { Remove-Item -Force $old; Write-Host "Removed the old $old" }
        Copy-Item (Join-Path $root "out\rsr200_onair.dll") $mods -Force
        Write-Host "Copied rsr200_onair.dll to $mods"
    }
}

# --- SDRangel: MSVC against SDRangel's own SoapySDR ABI ---
$sdrangel = Get-Setting "SDRangel"
if ($sdrangel -and (Wanted "sdrangel")) {
    Run-Step "SDRangel" {
        & (Join-Path $root "sdrangel\build-sdrangel-module.ps1") -SdrangelInstall $sdrangel
    }
}

# --- FoxSDR: MSVC against FoxSDR's SoapySDR ABI, started through start-foxsdr.cmd ---
$foxsdr = Get-Setting "FoxSDR"
if ($foxsdr -and (Wanted "foxsdr")) {
    Run-Step "FoxSDR" {
        & (Join-Path $root "foxsdr\build-foxsdr-module.ps1") -FoxsdrInstall $foxsdr -FtdiDll $ftdiForSteps -Rsr200Root $rsrRoot
    }
}

# --- SDR++: native module, built in the SDR++ source tree ---
$sdrpp = Get-Setting "SDRpp"
if ($sdrpp -and (Wanted "sdrpp")) {
    Run-Step "SDR++" {
        & (Join-Path $root "sdrpp\build-sdrpp-module.ps1") -Vcpkg (Get-Setting "Vcpkg" "C:\vcpkg") -SdrppRef (Get-Setting "SdrppRef" "master") -SdrppInstall $sdrpp
    }
}

# --- welle.io (and other rtl_tcp clients): rsr200_server.exe, an rtl_tcp server ---
if (Wanted "server") {
    Run-Step "server" {
        & (Join-Path $root "tools\rsr200_server\build-rsr200-server.ps1") -Install $bin -FtdiDll $ftdiForSteps -WelleIo (Get-Setting "WelleIo")
    }
}

# --- the control panel app (for every program): rsr200_control.exe + desktop shortcut ---
if (Wanted "control") {
    Run-Step "control" {
        & (Join-Path $root "tools\rsr200_control\build-rsr200-control.ps1") -Install $bin
    }
}

Write-Host ""
Write-Host "######## Summary ########" -ForegroundColor Cyan
if ($results.Count -eq 0) { Write-Host "Nothing to do: no program folder set in $Config." }
$failed = $false
foreach ($k in $results.Keys) {
    $v = $results[$k]
    if ($v -eq "OK") { Write-Host ("{0,-10} OK" -f $k) -ForegroundColor Green }
    else { Write-Host ("{0,-10} {1}" -f $k, $v) -ForegroundColor Red; $failed = $true }
}
if ($failed) { exit 1 }
