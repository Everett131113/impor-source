@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "ROOT=%~dp0..\.."

rem Runs read_file.impor with the native CLI. No CPython involved.
rem Keep this file pure ASCII: cmd.exe executes UTF-8 comment bytes.

if not exist "%ROOT%\impor_native.exe" goto no_native
"%ROOT%\impor_native.exe" run "read_file.impor"
goto done

:no_native
echo [error] impor_native.exe not found under "%ROOT%"

:done
echo.
pause