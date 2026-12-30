@echo off
setlocal
if not "%~1"=="" (
    echo Usage: build-x64.cmd
    exit /b 2
)
call "%~dp0VideoRenderer\build-x64.cmd" || exit /b 1
call "%~dp0AudioRenderer\build-x64.cmd" || exit /b 1
call "%~dp0ControlCenter\build-x64.cmd" || exit /b 1
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0build-support\package-bundle.ps1"
exit /b %ERRORLEVEL%
