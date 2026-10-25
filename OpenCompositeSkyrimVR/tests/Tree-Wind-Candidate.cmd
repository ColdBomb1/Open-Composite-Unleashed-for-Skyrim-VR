@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Select-TreeWindFix.ps1" -Mode Candidate
pause
