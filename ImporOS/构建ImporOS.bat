@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"
set "PYTHONPATH=C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.6.0"
echo.
echo   用 Impor 5.6.0 的 C 后端编译 ImporOS（更省事：pwsh -File build.ps1 一键构建+自检）
echo   编译期需要 Python + gcc，产物是独立 exe，运行时什么都不需要
echo.
echo   [说明] 必须用 gcc：--cc tcc 的产物里 system() 会挂死，跑不了文件系统
echo   [说明] gcc -O1 需要十分钟以上，这里用 -O0（约 8-12 秒），功能完全一致
echo.
cd /d "%~dp0src"
python -m impor build kernel.impor -o ..\ImporOS.exe --cc gcc -O0
if errorlevel 1 (
    echo.
    echo   [失败] 编译没有通过，看上面的报错。
) else (
    echo.
    echo   [完成] 已生成 ImporOS.exe
    echo   可以双击 启动ImporOS.bat 运行，或执行 ImporOS.exe --selftest 自检
)
echo.
pause
