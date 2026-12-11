@echo off
rem ============================================================
rem  install.bat -- 把 Impor (I++) 装成全局命令 impor
rem
rem  5.17.11 起是纯原生安装：不查 Python、不跑 pip。
rem  做的事：确保 impor_native.exe 存在，然后在
rem      %LOCALAPPDATA%\Impor\bin\impor.cmd
rem  写一个转发脚本。
rem
rem  想顺带写进用户 PATH：  install.bat --path
rem  想卸掉：                 del "%LOCALAPPDATA%\Impor\bin\impor.cmd"
rem ============================================================
chcp 65001 >nul
setlocal
set "IMPOR_HOME=%~dp0"
set "EXTRA="
if /i "%~1"=="--path" set "EXTRA=-AddPath"

echo 正在安装 Impor (I++) 命令行工具（原生，不需要 Python）...
powershell -NoProfile -ExecutionPolicy Bypass -File "%IMPOR_HOME%tools\install_native.ps1" %EXTRA%
if errorlevel 1 (
    echo.
    echo 安装失败。
    pause
    exit /b 1
)
echo.
echo 现在可以用：impor run 脚本.impor / impor test / impor build 脚本.impor -o 程序.exe
pause