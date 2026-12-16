@echo off
REM Impor low-level demo launcher (ASCII only, so cmd parses it safely)
if exist "%SystemRoot%\System32\chcp.com" "%SystemRoot%\System32\chcp.com" 65001 >nul
cd /d "%~dp0"
set ROOT=%~dp0..\..
if not exist "%ROOT%\impor_native.exe" (
  echo impor_native.exe not found. Keep this folder at Impor\examples\
  pause
  exit /b 1
)

for %%f in (01_*.impor 02_*.impor 03_*.impor 04_*.impor) do (
  echo.
  echo ================ %%f ================
  "%ROOT%\impor_native.exe" run "%%~ff"
)

echo.
echo Done. (disk demo needs an elevated window to read real sectors)
pause