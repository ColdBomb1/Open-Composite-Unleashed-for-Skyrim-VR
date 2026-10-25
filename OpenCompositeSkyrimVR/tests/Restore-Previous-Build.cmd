@echo off
if exist "%~dp0tree-wind-deployment.json" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Select-TreeWindFix.ps1" -Mode Control
    if errorlevel 1 goto done
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Test-Profile.ps1" -Mode Restore
:done
pause
