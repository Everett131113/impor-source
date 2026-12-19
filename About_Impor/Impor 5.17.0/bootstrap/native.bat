@echo off
rem ============================================================
rem  Impor native x64 backend - one-step entry
rem
rem  usage:  native.bat  foo.impor
rem  output: foo.exe in the same directory (PE32+, kernel32 only)
rem
rem  No Python and no C compiler involved in this step:
rem  pe_gen.exe was built by the self-hosted Impor compiler imporc,
rem  and it turns .impor source into machine code and a PE file by itself.
rem ============================================================
if "%~1"=="" (
    echo usage: native.bat ^<source.impor^>
    exit /b 2
)
"%~dp0pe_gen.exe" %*