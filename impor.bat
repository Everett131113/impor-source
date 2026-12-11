@echo off
rem ============================================================
rem  impor.bat -- launcher (native only by default)
rem
rem  Default path is impor_native.exe, written in Impor itself.
rem  Compiling and running need no CPython, no gcc, no tcc.
rem
rem  If impor_native.exe is missing (fresh clone), this script rebuilds it
rem  with impor\imporc.exe from launcher\impor_cli.impor (about 30 s, once).
rem  That bootstrap also needs no CPython.
rem
rem  Development fallback (the Python sources under impor\):
rem      set IMPOR_SOURCE=1
rem
rem  The onefile portable (13 MB, embeds CPython) is no longer used
rem  automatically; set IMPOR_SOURCE=1 if you really want CPython.
rem ============================================================
setlocal
set "IMPOR_HOME=%~dp0"

if defined IMPOR_SOURCE goto source

if not exist "%IMPOR_HOME%impor_native.exe" goto no_native
"%IMPOR_HOME%impor_native.exe" %*
exit /b %errorlevel%

:no_native
if not exist "%IMPOR_HOME%impor\imporc.exe" goto no_bootstrap

:bootstrap
echo [boot] impor_native.exe not found, rebuilding it from launcher\impor_cli.impor
echo [boot] about 30 seconds, only the first time
"%IMPOR_HOME%impor\imporc.exe" build "%IMPOR_HOME%launcher\impor_cli.impor" -o "%IMPOR_HOME%impor_native.exe"
if not exist "%IMPOR_HOME%impor_native.exe" goto boot_failed
"%IMPOR_HOME%impor_native.exe" %*
exit /b %errorlevel%

:boot_failed
echo [error] bootstrap failed: impor\imporc.exe could not build launcher\impor_cli.impor
exit /b 1

:no_bootstrap
echo [error] impor_native.exe not found in "%IMPOR_HOME%"
echo         and impor\imporc.exe is missing too, so there is nothing to bootstrap with
echo         run:  set IMPOR_SOURCE=1   (needs python on PATH)
exit /b 1

:source
if not exist "%IMPOR_HOME%impor\__main__.py" goto no_native
where python >nul 2>&1
if errorlevel 1 (
  echo [error] IMPOR_SOURCE=1 but python is not on PATH
  exit /b 1
)
set "PYTHONPATH=%IMPOR_HOME%"
set "PYTHONIOENCODING=utf-8"
python -m impor %*
exit /b %errorlevel%