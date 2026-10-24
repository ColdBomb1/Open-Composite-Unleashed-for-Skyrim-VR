@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Select-TemporalBushProbe.ps1" -Mode SkyMotionExtension
pause
