@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Capture-Current-DLSS.ps1" -NpcFullFrame
pause
