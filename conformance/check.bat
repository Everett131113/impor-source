@echo off
rem ============================================================
rem  conformance: golden check, no Python involved
rem
rem  usage:  check.bat                check all cases
rem          check.bat -Only 05       only cases containing "05"
rem          check.bat -UpdateGolden  regenerate golden (native, two-compiler agreement)
rem
rem  each case is compiled by impor\imporc.exe and the produced exe
rem  is compared byte by byte with conformance\golden\<case>.txt
rem ============================================================
setlocal
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS%" set "PS=powershell.exe"
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_native.ps1" %*
exit /b %errorlevel%