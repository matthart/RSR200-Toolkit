# Builds rsr200_control.exe, the RSR200 control panel in a window of its own,
# with Visual Studio, installs it and puts an "RSR200 Control" shortcut on the
# desktop.
#
# Needs: Visual Studio 2022 or its Build Tools with the C++ workload, CMake,
# internet once (CMake fetches the webview library from GitHub and the WebView2
# SDK headers from NuGet). The WebView2 runtime is part of Windows 10 and 11.
#
# Usage (PowerShell, in this folder):
#   powershell -ExecutionPolicy Bypass -File .\build-rsr200-control.ps1 -Install C:\radio\RSR200\bin [-NoShortcut]
param(
    [string]$Install = "",
    [switch]$NoShortcut
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $here "work\build"
if (Test-Path $build) { Remove-Item -Recurse -Force $build }

Write-Host "== rsr200_control (MSVC)"
cmake -S $here -B $build -A x64
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw "build failed" }
$exe = Join-Path $build "Release\rsr200_control.exe"
if (-not (Test-Path $exe)) { throw "rsr200_control.exe not found in $build\Release" }
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Remove-Item -LiteralPath (Join-Path $out "rsr200_control.exe") -Force -ErrorAction SilentlyContinue
Copy-Item $exe $out -Force
Write-Host "Built $out\rsr200_control.exe"

if ($Install -ne "") {
    if (-not (Test-Path $Install)) { [void][System.IO.Directory]::CreateDirectory($Install) }
    # Windows keeps the case of a file it overwrites: remove RSR200_control.exe (the
    # name until Dec 2026) first, so the new file is called rsr200_control.exe
    $old = Get-ChildItem -LiteralPath $Install -Filter "rsr200_control.exe" -ErrorAction SilentlyContinue | Where-Object { $_.Name -cne "rsr200_control.exe" }
    if ($old) { Remove-Item -LiteralPath $old.FullName -Force }
    Copy-Item $exe $Install -Force
    Write-Host "Copied to $Install"
    if (-not $NoShortcut) {
        try {
            $target = Join-Path $Install "rsr200_control.exe"
            $lnk = Join-Path ([Environment]::GetFolderPath("Desktop")) "RSR200 Control.lnk"
            $sh = New-Object -ComObject WScript.Shell
            $sc = $sh.CreateShortcut($lnk)
            $sc.TargetPath = $target
            $sc.WorkingDirectory = $Install
            $sc.Description = "RSR200 control panel"
            $sc.Save()
            Write-Host "Created the desktop shortcut $lnk"
        } catch {
            Write-Warning "No desktop shortcut created ($_). Start $target."
        }
    }
}
