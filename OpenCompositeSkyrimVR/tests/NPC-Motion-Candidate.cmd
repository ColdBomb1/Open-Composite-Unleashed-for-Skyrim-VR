@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Select-NpcMotionProbe.ps1" -Mode Candidate
pause
