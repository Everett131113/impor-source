@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo.
echo   ImporOS 内核自检（243 项断言，全过返回 0）
echo.
if exist "ImporOS.exe" (
    ImporOS.exe --selftest
    echo.
    echo   退出码 = %ERRORLEVEL%
) else (
    echo   [错误] 没有找到 ImporOS.exe，请先双击 构建ImporOS.bat
)
echo.
pause
