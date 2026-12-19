@echo off
REM Build + load the Impor-written kernel driver. ASCII only.
if exist "%SystemRoot%\System32\chcp.com" "%SystemRoot%\System32\chcp.com" 65001 >nul
cd /d "%~dp0"

net session >nul 2>&1
if errorlevel 1 (
  echo Asking for administrator...
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set ROOT=%~dp0..\..
if not exist "%ROOT%\impor_native.exe" (
  echo impor_native.exe not found. Keep this folder at Impor\examples\
  pause
  exit /b 1
)

echo.
echo ================ 1. build ImporTest.sys ================
for %%f in (01_*.impor) do "%ROOT%\impor_native.exe" run "%%~ff"

echo.
echo ================ 2. install it ================
for %%f in (02_*.impor) do "%ROOT%\impor_native.exe" run "%%~ff"

echo.
pause