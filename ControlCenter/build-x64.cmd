@echo off
setlocal
pushd "%~dp0" || exit /b 1
cargo build --locked --release || goto fail
if not exist "..\dist\" mkdir "..\dist" || goto fail
call :publish 9>"..\dist.package.lock" || goto fail
echo Built %~dp0..\dist\MPCControlCenter.exe
popd
exit /b 0
:publish
copy /y "target\release\MPCControlCenter.exe" "..\dist\MPCControlCenter.exe" >nul || exit /b 1
exit /b 0
:fail
popd
exit /b 1
