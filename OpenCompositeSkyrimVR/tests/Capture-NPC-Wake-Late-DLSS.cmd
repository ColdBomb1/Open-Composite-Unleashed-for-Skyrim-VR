@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Capture-Current-DLSS.ps1" -NpcRegion -FrameCount 64 -WarmupSeconds 50
pause
