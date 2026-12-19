@echo off
rem C compiler entry for the bootstrap chain (v5.19).
rem
rem Why this file exists: the 32-bit tcc output only has a 2GB address space and
rem no optimizer at all, so the self-hosted compiler produced code that ran
rem ~230x slower than the numeric fast path (which already used gcc -O3 -flto).
rem The old version only looked for gcc on PATH, so on a machine where gcc is
rem installed but not exported (Dev-Cpp / TDM / msys64) it silently fell back
rem to tcc. Now we look in the same places impor/cli.py already probes.
rem
rem Order: %IMPOR_CC64% -> PATH -> known install dirs -> bundled 64-bit tcc
rem        -> bundled 32-bit tcc (last resort, always works).
rem
rem NOTE: keep this file pure ASCII. cmd.exe reads .bat in the OEM codepage,
rem so UTF-8 Chinese comments get mis-decoded and stray bytes like & are run
rem as commands (that printed "not recognized ..." garbage on every build).
setlocal

rem Debug hook: set IMPOR_KEEP_C=<path> to keep the generated C next to the exe.
rem Off by default; costs nothing when unset.
if not "%IMPOR_KEEP_C%"=="" copy /y "%~1" "%IMPOR_KEEP_C%" >nul 2>nul

set "CC="
if not "%IMPOR_CC64%"=="" if exist "%IMPOR_CC64%" set "CC=%IMPOR_CC64%"
if not defined CC for /f "delims=" %%I in ('where gcc 2^>nul') do if not defined CC set "CC=%%I"
if not defined CC if exist "C:\Program Files (x86)\Dev-Cpp\MinGW64\bin\gcc.exe" set "CC=C:\Program Files (x86)\Dev-Cpp\MinGW64\bin\gcc.exe"
if not defined CC if exist "C:\msys64\mingw64\bin\gcc.exe" set "CC=C:\msys64\mingw64\bin\gcc.exe"
if not defined CC if exist "C:\TDM-GCC-64\bin\gcc.exe" set "CC=C:\TDM-GCC-64\bin\gcc.exe"
if not defined CC if exist "C:\mingw64\bin\gcc.exe" set "CC=C:\mingw64\bin\gcc.exe"

if not defined CC goto try_tcc64

rem Dev-Cpp / TDM gcc needs its own bin on PATH, otherwise cc1/as/ld are not
rem found and gcc exits 1 with empty stderr (looks like "failed, no message").
for %%I in ("%CC%") do set "PATH=%%~dpI;%PATH%"

set "ERRF=%TEMP%\impor_cc_try.txt"
if exist "%ERRF%" del "%ERRF%" >nul 2>nul

rem 1) -O3 -flto: what the numeric fast path uses; LTO widens inlining.
"%CC%" -std=gnu99 -O3 -flto -o "%~3" "%~1" -lm 2>"%ERRF%"
if not errorlevel 1 goto ok

rem 2) -O3 without LTO: some old binutils lack the LTO plugin.
"%CC%" -std=gnu99 -O3 -o "%~3" "%~1" -lm 2>"%ERRF%"
if not errorlevel 1 goto ok

rem 3) -O2: last gcc attempt, still far better than tcc.
"%CC%" -std=gnu99 -O2 -o "%~3" "%~1" -lm 2>"%ERRF%"
if not errorlevel 1 goto ok

rem All gcc attempts failed: hand the real errors back to the caller (imporc
rem turns them into an E2002 diagnostic with the raw text as evidence).
if exist "%ERRF%" type "%ERRF%" 1>&2
exit /b 1

:ok
if exist "%ERRF%" del "%ERRF%" >nul 2>nul
exit /b 0

:try_tcc64
if exist "%~dp0..\impor\tcc\x86_64-win32-tcc.exe" (
  "%~dp0..\impor\tcc\x86_64-win32-tcc.exe" %* 2>nul
  if not errorlevel 1 exit /b 0
)
"%~dp0..\impor\tcc\win32\tcc.exe" %*
exit /b %errorlevel%