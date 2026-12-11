@echo off
chcp 65001 >nul
cd /d "%~dp0"

rem Entry point: run the sample with the native CLI written in Impor.
rem No CPython is involved. This file must stay pure ASCII, otherwise
rem cmd.exe (code page 936) will try to execute the comment bytes.

if exist "%~dp0impor_native.exe" goto run
echo [error] impor_native.exe not found.
goto after_run

:run
"%~dp0impor_native.exe" run "examples\quickstart\hello.impor"

:after_run
if exist "examples\quickstart\_welcome.txt" type "examples\quickstart\_welcome.txt"
pause