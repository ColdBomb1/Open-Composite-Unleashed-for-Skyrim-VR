@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Select-WideSkyMotion.ps1" -Mode Candidate
pause
