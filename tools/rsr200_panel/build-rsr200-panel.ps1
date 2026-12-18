# Builds rsr200_panel.exe, the RSR200 control panel in a window of its own,
# with Visual Studio, installs it and puts an "RSR200 panel" shortcut on the
# desktop.
#
# Needs: Visual Studio 2022 or its Build Tools with the C++ workload, CMake,
# internet once (CMake fetches the webview library from GitHub and the WebView2
# SDK headers from NuGet). The WebView2 runtime is part of Windows 10 and 11.
#
# Usage (PowerShell, in this folder):
#   powershell -ExecutionPolicy Bypass -File .\build-rsr200-panel.ps1 -Install C:\radio\RSR200_CONFIG [-NoShortcut]
param(
    [string]$Install = "",
    [switch]$NoShortcut
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $here "work\build"
if (Test-Path $build) { Remove-Item -Recurse -Force $build }

Write-Host "== rsr200_panel (MSVC)"
cmake -S $here -B $build -A x64
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
cmake --build $build --config Release
if ($LASTEXITCODE -ne 0) { throw "build failed" }
$exe = Join-Path $build "Release\rsr200_panel.exe"
if (-not (Test-Path $exe)) { throw "rsr200_panel.exe not found in $build\Release" }
$out = Join-Path $here "out"
if (-not (Test-Path $out)) { [void][System.IO.Directory]::CreateDirectory($out) }
Copy-Item $exe $out -Force
Write-Host "Built $out\rsr200_panel.exe"

if ($Install -ne "") {
    if (-not (Test-Path $Install)) { [void][System.IO.Directory]::CreateDirectory($Install) }
    Copy-Item $exe $Install -Force
    Write-Host "Copied to $Install"
    if (-not $NoShortcut) {
        try {
            $target = Join-Path $Install "rsr200_panel.exe"
            $lnk = Join-Path ([Environment]::GetFolderPath("Desktop")) "RSR200 panel.lnk"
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
