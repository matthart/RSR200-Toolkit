# Moves an install from the old single folder (e.g. C:\radio\RSR200_CONFIG,
# used up to 1.2.0's development) to the new layout under -Rsr200Root:
#
#   <Root>\bin      rsr200_server.exe, rsr200_control.exe, FTD3XXWU.dll, start-*.cmd
#   <Root>\config   rsr200.conf (and its backups)
#   <Root>\modules  SoapySDR modules for FoxSDR, one folder per ABI (0.9, 0.8 ...)
#
#   powershell -ExecutionPolicy Bypass -File .\tools\migrate-install.ps1 -Old C:\radio\RSR200_CONFIG -Rsr200Root C:\radio\RSR200
#
# Moves FTD3XXWU.dll, rsr200.conf* and modules<ABI>; deletes the old programs
# (rsr200_tcp.exe, rsr200_panel.exe and their starters, which the build makes
# again under their new names) and the desktop shortcut "RSR200 panel". In
# rsr200.conf it renames [rsr200_tcp] to [rsr200_server] and points ftdi_dll
# to the new place; RSR200_CONFIG (user environment) then names the new file.
# Other files stay where they are; the folder is removed when it is empty.
#
# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [Parameter(Mandatory = $true)][string]$Old,
    [Parameter(Mandatory = $true)][string]$Rsr200Root
)
$ErrorActionPreference = "Stop"
if (-not (Test-Path $Old)) { Write-Host "Nothing to move: $Old does not exist."; return }
if ([System.IO.Path]::GetFullPath($Old).TrimEnd('\') -eq [System.IO.Path]::GetFullPath($Rsr200Root).TrimEnd('\')) {
    throw "The old folder and the new one are the same ($Rsr200Root)."
}
$bin = Join-Path $Rsr200Root "bin"
$config = Join-Path $Rsr200Root "config"
$modules = Join-Path $Rsr200Root "modules"
foreach ($d in $bin, $config, $modules) { if (-not (Test-Path $d)) { [void][System.IO.Directory]::CreateDirectory($d) } }
Write-Host "Moving $Old to the new layout in $Rsr200Root"

function Move-One([string]$from, [string]$toDir) {
    $to = Join-Path $toDir (Split-Path -Leaf $from)
    if (Test-Path $to) {
        Write-Host "  kept $to (already there); left $from"
        return
    }
    Move-Item $from $toDir
    Write-Host "  $from -> $toDir"
}

$dll = Join-Path $Old "FTD3XXWU.dll"
if (Test-Path $dll) { Move-One $dll $bin }
Get-ChildItem $Old -File -Filter "rsr200.conf*" | ForEach-Object { Move-One $_.FullName $config }
Get-ChildItem $Old -Directory -Filter "modules*" | ForEach-Object {
    $abi = $_.Name.Substring("modules".Length)
    if ($abi -eq "") { return }
    $to = Join-Path $modules $abi
    if (Test-Path $to) { Write-Host "  kept $to (already there); left $($_.FullName)"; return }
    Move-Item $_.FullName $to
    Write-Host "  $($_.FullName) -> $to"
}
foreach ($f in "rsr200_tcp.exe", "rsr200_panel.exe", "rsr200-panel.cmd", "start-welle-io.cmd", "start-foxsdr.cmd") {
    $p = Join-Path $Old $f
    if (Test-Path $p) { Remove-Item -Force $p; Write-Host "  removed $p (the build makes it again in $bin)" }
}
$desktop = [Environment]::GetFolderPath("Desktop")
$lnk = if ($desktop) { Join-Path $desktop "RSR200 panel.lnk" } else { "" }
if ($lnk -and (Test-Path $lnk)) { Remove-Item -Force $lnk; Write-Host "  removed the desktop shortcut 'RSR200 panel' (now 'RSR200 Control')" }

# rsr200.conf: the server's own section has the new exe name; ftdi_dll the new place.
$conf = Join-Path $config "rsr200.conf"
if (Test-Path $conf) {
    $text = Get-Content -Raw $conf
    $new = [regex]::Replace($text, '(?im)^(\s*)\[rsr200_tcp\]', '$1[rsr200_server]')
    $new = $new.Replace("rsr200_tcp.exe", "rsr200_server.exe")
    $newDll = Join-Path $bin "FTD3XXWU.dll"
    $new = [regex]::Replace($new, '(?m)^([ \t]*ftdi_dll[ \t]*=[ \t]*).*FTD3XXWU\.dll[ \t]*$', "`${1}$($newDll.Replace('$', '$$'))")
    if ($new -ne $text) {
        Set-Content -Encoding ASCII -NoNewline -Path $conf -Value $new
        Write-Host "  updated $conf ([rsr200_server], ftdi_dll = $newDll)"
    }
    $env:RSR200_CONFIG = $conf
    [Environment]::SetEnvironmentVariable("RSR200_CONFIG", $conf, "User")
    Write-Host "  RSR200_CONFIG=$conf for your user"
}

$left = @(Get-ChildItem -Force $Old)
if ($left.Count -eq 0) {
    Remove-Item $Old
    Write-Host "Removed the empty folder $Old"
} else {
    Write-Host "Left in ${Old}: $(($left | ForEach-Object { $_.Name }) -join ', ')" -ForegroundColor Yellow
    Write-Host "(Not ours, so not moved. Delete the folder yourself once you don't need them.)" -ForegroundColor Yellow
}
