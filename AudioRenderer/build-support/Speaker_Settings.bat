@echo off
setlocal
set "runner=%SystemRoot%\System32\rundll32.exe"
if defined PROCESSOR_ARCHITEW6432 set "runner=%SystemRoot%\Sysnative\rundll32.exe"
"%runner%" "%~dp0MPCAR64.ax",SpeakerSettingsW
