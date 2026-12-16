# Creates the RSR200 settings file rsr200.conf in a folder of your choice and
# points the driver to it (user environment variable RSR200_CONFIG).
#
#   powershell -ExecutionPolicy Bypass -File .\tools\setup-settings.ps1 -Folder C:\radio\RSR200_DLL [-FtdiDll C:\radio\RSR200_DLL\FTD3XXWU.dll]
#
# An existing rsr200.conf there is kept. Without one, the file of the default
# place (%APPDATA%\SoapyRSR200\rsr200.conf) is moved over if there is one,
# else rsr200.conf.example is copied. A [rsr200_tcp] section is added if missing.
#
# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [Parameter(Mandatory = $true)][string]$Folder,
    [string]$FtdiDll = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not (Test-Path $Folder)) { [void][System.IO.Directory]::CreateDirectory($Folder) }
$conf = Join-Path $Folder "rsr200.conf"
$oldConf = Join-Path $env:APPDATA "SoapyRSR200\rsr200.conf"

if (-not (Test-Path $conf)) {
    if ((Test-Path $oldConf) -and ($oldConf -ne $conf)) {
        Copy-Item $oldConf $conf
        Rename-Item $oldConf "rsr200.conf.moved" -Force
        Write-Host "Moved $oldConf to $conf (the old one is now rsr200.conf.moved)"
    } else {
        $text = Get-Content -Raw (Join-Path $root "rsr200.conf.example")
        if ($FtdiDll -ne "") { $text = $text.Replace("# ftdi_dll = C:\path\to\FTD3XXWU.dll", "ftdi_dll = $FtdiDll") }
        Set-Content -Encoding ASCII -NoNewline -Path $conf -Value $text
        Write-Host "Created $conf"
    }
}
$text = Get-Content -Raw $conf
if ($FtdiDll -ne "" -and $text -match '(?m)^[ \t]*ftdi_dll[ \t]*=.*$' -and $Matches[0].Trim() -ne "ftdi_dll = $FtdiDll") {
    $text = [regex]::Replace($text, '(?m)^[ \t]*ftdi_dll[ \t]*=.*$', "ftdi_dll = $($FtdiDll.Replace('$', '$$'))")
    Set-Content -Encoding ASCII -NoNewline -Path $conf -Value $text
    Write-Host "Set ftdi_dll = $FtdiDll in $conf"
}
if ($text -notmatch '(?im)^\s*\[rsr200_tcp(\.exe)?\]') {
    Add-Content -Encoding ASCII -Path $conf -Value "`r`n[rsr200_tcp]`r`n# welle.io (DAB, Band III) through rsr200_tcp: always the VHF input.`r`ninput1 = vhf`r`n# vhf_preamp = true`r`n"
    Write-Host "Added a [rsr200_tcp] section (welle.io: VHF input) to $conf"
}

if ([Environment]::GetEnvironmentVariable("RSR200_CONFIG", "User") -ne $conf) {
    [Environment]::SetEnvironmentVariable("RSR200_CONFIG", $conf, "User")
    Write-Host "Set RSR200_CONFIG=$conf for your user (programs started from now on read it)"
}
Write-Host "Settings file: $conf"
