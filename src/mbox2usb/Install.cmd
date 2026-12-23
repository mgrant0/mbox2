@echo off
if not exist "%~dp0install.ps1" (echo Unpack the whole zip first, then run Install.cmd from the unpacked folder.& pause & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1"
if errorlevel 1 pause
