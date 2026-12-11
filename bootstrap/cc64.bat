@echo off
rem ===========================================================================
rem cc64.bat -- C compiler entry used by the self-hosting bootstrap chain.
rem
rem Why 64-bit: a 32-bit tcc build only has a 2 GB address space, while
rem compiling the Impor seed itself peaks around 2.0 GB and would hit
rem MemoryError [E1013]. So PATH gcc wins, bundled tcc is the fallback.
rem
rem Usage (same shape as tcc):  cc64.bat out2.c -o out2.exe
rem
rem IMPORTANT: keep this file pure ASCII. cmd.exe parses .bat files in the
rem OEM code page (936 on zh-CN). A UTF-8 Chinese rem line gets mis-decoded
rem and cmd ends up executing fragments of it, printing
rem   'xxx' is not recognized as an internal or external command
rem which is exactly what used to happen here. ASCII only = no surprise.
rem ===========================================================================
setlocal

if "%~1"=="" goto usage
if "%~3"=="" goto usage

set "SRC=%~1"
set "OUT=%~3"

rem ---- v7.6: IMPOR_CC=tcc skips the PATH gcc probe entirely ----
rem Use this to prove the chain does not need a system gcc at all:
rem the bundled x86_64 tcc is enough. Kept opt-in because gcc -O0 is the
rem path the seed compile was tuned against near the 2 GB peak.
if /i "%IMPOR_CC%"=="tcc" goto fallback

rem ---- prefer 64-bit gcc from PATH ----------------------------------------
where gcc >nul 2>nul
if errorlevel 1 goto fallback

rem -O0 is deliberate: the seed compile already peaks near 2 GB.
rem NOTE: do NOT add -Wl,--no-insert-timestamp here. The bundled MinGW gcc is
rem TDM 4.8.1 and its ld rejects that option (link fails with rc=1). Byte-level
rem reproducibility of B/C/D is measured with the bundled x86_64 tcc instead.
gcc -std=c99 -O0 -o "%OUT%" "%SRC%"
if errorlevel 1 (
    echo [cc64] gcc failed
    exit /b 1
)
exit /b 0

:fallback
rem ---- v5.17.3: bundled 64-bit tcc (x86_64-win32-tcc.exe) before 32-bit tcc --
rem The tcc bundle already ships a real x86_64 backend. Using it keeps the
rem whole chain 64-bit (no 2 GB address space cap) even on machines with no
rem MinGW installed -- that is the common case on Windows.
set "TCC64=%~dp0..\impor\tcc\win32\x86_64-win32-tcc.exe"
if exist "%TCC64%" (
    rem -Wl,-stack,67108864 : 64 MB reserve. Imporc recurses deeply over a
    rem 110 KB source; tcc's 1 MB default blows it with 0xC00000FD.
    "%TCC64%" "%SRC%" -o "%OUT%" -Wl,-stack,67108864
    if errorlevel 1 (
        echo [cc64] bundled x86_64 tcc failed
        exit /b 1
    )
    exit /b 0
)

set "TCC=%~dp0..\impor\tcc\win32\tcc.exe"
if not exist "%TCC%" (
    echo [cc64] no 64-bit gcc on PATH and bundled tcc not found:
    echo        %TCC%
    echo [cc64] install MinGW-w64 gcc, or restore tcc.exe under impor\tcc\win32
    exit /b 9009
)
echo [cc64] gcc not found, falling back to 32-bit tcc (2 GB limit)
"%TCC%" "%SRC%" -o "%OUT%"
exit /b %errorlevel%

:usage
echo usage: cc64.bat source.c -o output.exe
exit /b 2