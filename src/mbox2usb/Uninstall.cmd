@echo off
if not exist "%~dp0uninstall.ps1" (echo Unpack the whole zip first, then run Uninstall.cmd from the unpacked folder.& pause & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall.ps1"
if errorlevel 1 pause
