@echo off
rem Opens the RSR200 control panel: rsr200_control.exe if it is next to this file,
rem else Edge or Chrome as a small app window. The pin button keeps it on top.
rem Optional argument: the control port, default 55590.
rem   rsr200-control.cmd [port]
setlocal
set PORT=%~1
if "%PORT%"=="" set PORT=55590
set URL=http://127.0.0.1:%PORT%/
set ARGS=--app=%URL% --window-size=420,820

if exist "%~dp0rsr200_control.exe" (
  start "" "%~dp0rsr200_control.exe" %PORT%
  exit /b 0
)

for %%B in (
  "%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe"
  "%ProgramFiles%\Microsoft\Edge\Application\msedge.exe"
  "%ProgramFiles%\Google\Chrome\Application\chrome.exe"
  "%ProgramFiles(x86)%\Google\Chrome\Application\chrome.exe"
  "%LocalAppData%\Google\Chrome\Application\chrome.exe"
) do (
  if exist %%B (
    start "" %%B %ARGS%
    exit /b 0
  )
)
rem No Edge or Chrome found: the default browser (stay on top needs Edge or Chrome)
start "" %URL%
