@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "vs="
for /f "usebackq tokens=*" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vs=%%I"
if not defined vs exit /b 1
call "%vs%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 -no_logo || exit /b 1
if not exist _bin mkdir _bin
set "out=%~dp0..\dist"
call :build 9>"%~dp0..\dist.package.lock" || exit /b 1
exit /b 0

:build
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0..\build-support\edition-version.ps1" AudioRenderer || exit /b 1
if not exist "%out%" mkdir "%out%" || exit /b 1
rc /nologo /i Source\Settings /i Resources /fo _bin\Calibration.res Resources\Calibration.rc || exit /b 1
cl /nologo /W4 /WX /O2 /MT /EHsc /std:c++17 /DUNICODE /D_UNICODE /LD Source\Renderer\PassRenderer.cpp _bin\Calibration.res /Fo_bin\PassRenderer.obj /link /OUT:"%out%\MPCAR64.ax" /IMPLIB:_bin\MPCAR64.lib /DEF:Source\Renderer\PassRenderer.def /WX strmiids.lib ole32.lib oleaut32.lib advapi32.lib dxguid.lib uuid.lib user32.lib gdi32.lib || exit /b 1
dumpbin /nologo /exports /dependents "%out%\MPCAR64.ax"
