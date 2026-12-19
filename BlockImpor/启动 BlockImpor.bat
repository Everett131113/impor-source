@echo off
chcp 936 >nul
setlocal enabledelayedexpansion
set IMPOR_RUN_NATIVE=0
cd /d "%~dp0"
rem 自动找最新版本的 Impor 解释器，Impor 以后再升级也不用改这里
set "ROOT=C:\Users\41482\Desktop\Impor_Master_Files\About_Impor"
set "IMPY="
for /f "delims=" %%d in ('dir /b /ad /o-d "%ROOT%\Impor*" 2^>nul') do (
    if not defined IMPY if exist "%ROOT%\%%d\Impor.py" set "IMPY=%ROOT%\%%d\Impor.py"
)
if not defined IMPY (
    echo [错误] 没找到 Impor 解释器，应该是：%ROOT%\Impor x.y.z\Impor.py
    pause
    exit /b 1
)
echo 正在启动 BlockImpor，解释器：!IMPY!
py -3.11 -X utf8 "!IMPY!" run "BlockImpor.impor"
if errorlevel 1 (
    echo.
    echo 程序退出了，按任意键关闭窗口。
    pause >nul
)
endlocal