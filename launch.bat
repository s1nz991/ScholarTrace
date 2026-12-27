@echo off
setlocal
pushd "%~dp0"
if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    echo MSYS2 is required. Install it and run setup-windows.bat.
    popd
    pause
    exit /b 1
)
set "MSYSTEM=MSYS"
set "CHERE_INVOKING=1"
"%MSYS2_ROOT%\usr\bin\bash.exe" --login scripts/windows-launch.sh "%~1"
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" pause
exit /b %RESULT%
