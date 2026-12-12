@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "ROOT=%~dp0..\.."

rem Low-level demo: memory / CPU / machine code / kernel. Pure ASCII on purpose:
rem cmd.exe would try to execute UTF-8 bytes in comments.

if not exist "%ROOT%\impor_native.exe" goto no_native
"%ROOT%\impor_native.exe" run "overview.impor"
goto done

:no_native
echo [error] impor_native.exe not found under "%ROOT%"

:done
echo.
pause