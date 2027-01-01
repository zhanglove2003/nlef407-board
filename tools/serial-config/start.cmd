@echo off
setlocal
cd /d "%~dp0"
where py >nul 2>&1
if errorlevel 1 (
    python -B gui.py
) else (
    py -3 -B gui.py
)
if errorlevel 1 pause
