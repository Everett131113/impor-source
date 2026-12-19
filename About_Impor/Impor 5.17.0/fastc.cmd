@echo off
rem fastc.cmd - build/run/stat entry for the pure C front end (no Python)
rem usage:
rem   fastc.cmd build <file.impor> [-o out.exe]
rem   fastc.cmd run   <file.impor>
rem   fastc.cmd stats [dir]      count how many .impor files fit the fast subset
rem NOTE: keep this file ASCII + CRLF; cmd.exe cannot parse UTF-8 Chinese comments.
setlocal enabledelayedexpansion
cd /d "%~dp0"

if "%~1"=="" goto usage
if /i "%~1"=="stats" goto stats
if /i "%~1"=="help" goto usage
if "%~2"=="" goto usage

set MODE=%~1
set SRC=%~2
set OUTEXE=%~3
if /i "%OUTEXE%"=="-o" set OUTEXE=%~4
if "%OUTEXE%"=="" set OUTEXE=%~dpn2_fast.exe
set TMPC=%TEMP%\fastc_%~n2.c

tools\fastc\fastc.exe "%SRC%" "%TMPC%"
set RC=%errorlevel%
if "%RC%"=="3" goto outside
if "%RC%"=="0" goto compile
echo fastc: front end failed rc=%RC%
exit /b %RC%

:outside
echo fastc: file is outside the fast subset, use impor run / impor build instead
exit /b 3

:compile
impor\tcc\win32\x86_64-win32-tcc.exe "%TMPC%" -o "%OUTEXE%"
if errorlevel 1 goto tccfail
echo built %OUTEXE%
if /i "%MODE%"=="run" "%OUTEXE%"
exit /b 0

:tccfail
echo fastc: tcc failed
exit /b 1

:stats
set SDIR=%~2
if "%SDIR%"=="" set SDIR=.
if not exist "%SDIR%" (
  echo fastc: directory not found: %SDIR%
  exit /b 4
)
set OK=0
set OUT=0
set BAD=0
set TOT=0
set REP=%TEMP%\fastc_stats.log
set ERF=%TEMP%\fastc_stats_err.txt
if exist "%REP%" del "%REP%"
for /r "%SDIR%" %%F in (*.impor) do (
  set /a TOT+=1
  rem run inside the case directory with a bare file name, so error text
  rem never contains an absolute path (non-ASCII paths print as ?? in GBK).
  pushd "%%~dpF" >nul
  "%~dp0tools\fastc\fastc.exe" "%%~nxF" "%TEMP%\fastc_stats_out.c" >nul 2>"%ERF%"
  set RC=!errorlevel!
  popd >nul
  if !RC!==0 (
    set /a OK+=1
  ) else if !RC!==3 (
    set /a OUT+=1
    set LAST=
    for /f "usebackq delims=" %%L in ("%ERF%") do set LAST=%%L
    >>"%REP%" echo   [fallback] %%~nxF   !LAST!
  ) else (
    set /a BAD+=1
    >>"%REP%" echo   [error]    %%~nxF   rc=!RC!
  )
)
if %TOT%==0 (
  echo fastc: no .impor files under %SDIR%
  exit /b 0
)
set /a PCT=(OK*1000)/TOT
set /a PI=PCT/10
set /a PF=PCT%%10
echo.
echo coverage report: %SDIR%
echo   passed   %OK%
echo   fallback %OUT%
echo   error    %BAD%
echo   total    %TOT%    coverage %PI%.%PF%%%
if exist "%REP%" type "%REP%"
if exist "%REP%" del "%REP%"
exit /b 0

:usage
echo usage: fastc.cmd build ^<file.impor^> [-o out.exe]
echo        fastc.cmd run   ^<file.impor^>
echo        fastc.cmd stats [dir]
exit /b 1
