@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "ROOT=%~dp0..\.."

rem Raw sector read of \\.\PhysicalDrive0. Needs Administrator.
if not exist "%ROOT%\impor_native.exe" goto no_native
"%ROOT%\impor_native.exe" run "disk.impor"
goto done

:no_native
echo [error] impor_native.exe not found under "%ROOT%"

:done
echo.
pause