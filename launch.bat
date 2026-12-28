@echo off
setlocal EnableExtensions

REM ============================================================================
REM ScholarTrace Desktop Launcher for Windows 10/11 (Double-Click Ready)
REM Launches native scholartrace.exe and opens the desktop-style web GUI in
REM Microsoft Edge or Google Chrome (--app mode) with safe lifecycle cleanup.
REM Usage:
REM   launch.bat                Start ScholarTrace desktop window
REM   launch.bat --backend-only Start (or reuse) backend and exit when ready
REM   launch.bat --status       Print /api/health status
REM   launch.bat --stop         Gracefully stop the managed backend
REM ============================================================================

cd /d "%~dp0"

if not exist "%~dp0scripts\windows_launcher.ps1" (
    echo [ScholarTrace] ERROR: scripts\windows_launcher.ps1 is missing.
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\windows_launcher.ps1" %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    if "%~1"=="" (
        echo.
        pause
    )
)
exit /b %RC%
