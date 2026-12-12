@echo off
chcp 65001 >nul
cd /d "%~dp0"
where py >nul 2>nul
if errorlevel 1 (python upgrade.py %1) else (py -3 upgrade.py %1)
pause
