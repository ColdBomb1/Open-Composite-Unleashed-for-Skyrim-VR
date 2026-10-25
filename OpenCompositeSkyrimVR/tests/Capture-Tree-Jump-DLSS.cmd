@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Capture-Current-DLSS.ps1" -KitDirectory "%~dp0." -TreeMotionRegion -FrameCount 64 -WarmupSeconds 20
pause
