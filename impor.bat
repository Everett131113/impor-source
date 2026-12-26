@echo off
rem ============================================================
rem  impor.bat -- launcher (native only)
rem
rem  Everything here is Impor itself: impor_native.exe is written in Impor,
rem  impor\imporc.exe compiles Impor, and the bundled tcc emits the exe.
rem  No CPython, no gcc, no separate tcc install.
rem
rem  If impor_native.exe is missing (fresh clone), this script rebuilds it
rem  with impor\imporc.exe from launcher\impor_cli.impor (about 30 s, once).
rem
rem  5.17.11: the old CPython fallback (set IMPOR_SOURCE=1) is gone.
rem  The Python reference implementation now lives in _archive_python\impor\
rem  and is only kept for reference -- it is not wired to any entry point.
rem ============================================================
setlocal
set "IMPOR_HOME=%~dp0"

if not exist "%IMPOR_HOME%impor_native.exe" goto no_native
rem --- pkg aliases: native CLI only knows "pkg <sub>", map the common spellings.
rem     keeps install/installed/remove working on machines without CPython.
if /i "%~1"=="installed" ( "%IMPOR_HOME%impor_native.exe" pkg list & exit /b %errorlevel% )
if /i "%~1"=="install"   ( "%IMPOR_HOME%impor_native.exe" pkg install %2 & exit /b %errorlevel% )
if /i "%~1"=="remove"    ( "%IMPOR_HOME%impor_native.exe" pkg remove %2 & exit /b %errorlevel% )
if /i "%~1"=="uninstall" ( "%IMPOR_HOME%impor_native.exe" pkg remove %2 & exit /b %errorlevel% )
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
echo         restore impor\imporc.exe from _backup_* or from a release package, then retry
exit /b 1