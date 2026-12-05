@echo off
rem Walker: gets the build tools (asks first), builds the launcher and starts it. See README.md.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\bootstrap.ps1"
if errorlevel 1 pause
