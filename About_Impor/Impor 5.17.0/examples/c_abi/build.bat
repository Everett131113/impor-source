@echo off
setlocal
cd /d "%~dp0"
rem 5.17.11：原生管线（imporc）只产出 .exe，暂不支持 --lib 产出 .dll，
rem 所以这里不再回落到 python ..\..\Impor.py。若目录里已有 lib.dll 就直接复用。
if not exist "lib.dll" (
  echo [说明] 原生管线暂不支持生成 DLL，本示例需要一个预先构建好的 lib.dll。
  echo        退出码 1，未调用任何 Python。
  exit /b 1
)
..\..\impor\tcc\win32\tcc.exe demo.c lib.dll -o demo.exe
if errorlevel 1 exit /b 1
demo.exe
