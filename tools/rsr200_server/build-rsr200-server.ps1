# Builds rsr200_server.exe, the RSR200 as an rtl_tcp server for welle.io and other
# rtl_tcp clients, with Visual Studio, and installs it.
#
# Needs: Visual Studio 2022 or its Build Tools with the C++ workload, CMake.
# No SoapySDR, no vcpkg.
#
# Usage (PowerShell, in this folder):
#   powershell -ExecutionPolicy Bypass -File .\build-rsr200-server.ps1 -Install C:\radio\rsr200_server [-FtdiDll C:\RSR200\FTD3XXWU.dll] [-WelleIo C:\radio\welle.io]
#
# -Install: folder for rsr200_server.exe (created if needed).
# -FtdiDll: the x64 FTD3XXWU.dll, copied next to rsr200_server.exe.
# -WelleIo: welle.io's folder; creates start-welle-io.cmd in -Install, which
#           starts rsr200_server and then welle.io.
param(
    [string]$Install = "",
    [string]$FtdiDll = "",
    [string]$WelleIo = ""
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $here "work\build"
if (Test-Path $build) { Remove-Item -Recurse -Force $build }

Write-Host "== rsr200_server (MSVC)"
cmake -S $here -B $build -A x64
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw "build failed" }
$exe = Join-Path $build "Release\rsr200_server.exe"
if (-not (Test-Path $exe)) { throw "rsr200_server.exe not found in $build\Release" }
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Copy-Item $exe $out -Force
Write-Host "Built $out\rsr200_server.exe"

if ($Install -ne "") {
    if (-not (Test-Path $Install)) { [void][System.IO.Directory]::CreateDirectory($Install) }
    Copy-Item $exe $Install -Force
    Write-Host "Copied to $Install"
    # Opens the control panel in its own window (works with rsr200_server and with the driver in OnAir ...)
    Copy-Item (Join-Path $here "..\..\panel\rsr200-control.cmd") $Install -Force
    Write-Host "Copied rsr200-control.cmd to $Install"
    if ($FtdiDll -ne "") {
        if (-not (Test-Path $FtdiDll)) { throw "$FtdiDll not found" }
        $target = Join-Path $Install (Split-Path -Leaf $FtdiDll)
        if ([System.IO.Path]::GetFullPath($FtdiDll) -ne [System.IO.Path]::GetFullPath($target)) {
            Copy-Item $FtdiDll $Install -Force
            Write-Host "Copied $(Split-Path -Leaf $FtdiDll) to $Install"
        }
    }
    if ($WelleIo -ne "") {
        $welleExe = Join-Path $WelleIo "welle-io.exe"
        if (-not (Test-Path $welleExe)) { Write-Warning "$welleExe not found; start-welle-io.cmd starts it anyway." }
        $cmd = Join-Path $Install "start-welle-io.cmd"
        @"
@echo off
rem Starts the RSR200 rtl_tcp server in its own window, then welle.io.
rem In welle.io choose rtl_tcp, address 127.0.0.1, port 1234 (once).
rem section=welle-io: the server reads [welle-io] of rsr200.conf (VHF input).
start "RSR200 rtl_tcp server (welle.io)" "%~dp0rsr200_server.exe" section=welle-io %*
timeout /t 3 /nobreak >nul
start "" "$welleExe"
"@ | Set-Content -Encoding ASCII $cmd
        Write-Host "Created $cmd"
    }
}
