@echo off
REM Unload the driver and delete its service key. ASCII only.
if exist "%SystemRoot%\System32\chcp.com" "%SystemRoot%\System32\chcp.com" 65001 >nul
cd /d "%~dp0"

net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set ROOT=%~dp0..\..
for %%f in (03_*.impor) do "%ROOT%\impor_native.exe" run "%%~ff"
echo.
pause