@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo.
echo   ImporOS - 原生 x86-64 系统外壳
echo   正在启动...
echo.
if exist "ImporOS.exe" (
    ImporOS.exe %*
) else (
    echo   [错误] 没有找到 ImporOS.exe，请先双击 构建ImporOS.bat
)
echo.
pause
