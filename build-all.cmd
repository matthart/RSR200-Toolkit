@echo off
rem Builds and installs the RSR200 driver for all programs set in build-all.json.
rem Double-click it, or run it in a console. See build-all.ps1.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-all.ps1" %*
echo.
pause
