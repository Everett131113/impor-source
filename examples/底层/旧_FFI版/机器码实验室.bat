@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "ROOT=%~dp0..\.."

rem Machine-code lab: run raw x64 instructions from an Impor script.
rem Pure ASCII on purpose: cmd.exe would try to execute UTF-8 bytes in comments.

if not exist "%ROOT%\impor_native.exe" goto no_native
"%ROOT%\impor_native.exe" run "machine.impor"
goto done

:no_native
echo [error] impor_native.exe not found under "%ROOT%"

:done
echo.
pause