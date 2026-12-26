@echo off
rem Rebuild the binding DLL (x64).
rem 2026-12-20 更新：本机 Dev-Cpp 的 gcc 已损坏（cc1.exe 缺失，任何编译都 exit 1 且无输出），
rem 因此优先用随包 tcc 构建。tcc 不会自动处理 winsock2 头，需要 tccshim\ 下的最小垫片
rem 和 ws2_32.def 导入库；tcc -shared 也不会自动导出符号，源码里用 IMPOR_API 宏显式导出。
setlocal
cd /d "%~dp0"
set TD=%~dp0..\..\dist\Impor-5.17.1-x64\impor\tcc\win64
set TCC=%TD%\tcc.exe

if not exist "%TCC%" goto usegcc

echo Compiling with tcc (shim: tccshim) ...
rem 注意：目标 DLL 若被占用（360 扫描、残留进程仍加载着它），直接 -o 目标名会报
rem "Permission denied"。所以先编到临时名，再替换。替换前请结束加载过本 DLL 的进程
rem （例如还在跑的 srv*.exe）。
"%TCC%" -I"%~dp0tccshim" -I"%TD%\include\winapi" -I"%TD%\include" -shared -o "build_new.dll" impor_bind_socket.c "tccshim\ws2_32.def"
if errorlevel 1 (
  echo [FAILED] tcc compile error.
  exit /b 1
)
move /y "build_new.dll" "impor_bind_socket.dll" >nul
if errorlevel 1 (
  echo [FAILED] cannot replace impor_bind_socket.dll - it is still loaded by some process.
  del /q "build_new.dll" >nul 2>nul
  exit /b 1
)
echo [OK] impor_bind_socket.dll rebuilt by tcc.
dir /b impor_bind_socket.dll
endlocal
exit /b 0

:usegcc
echo tcc not found, falling back to gcc ...
where gcc >nul 2>nul
if errorlevel 1 (
  echo [ERROR] neither tcc nor gcc available.
  exit /b 1
)
gcc -shared -O2 -Wall -o impor_bind_socket.dll impor_bind_socket.c -lws2_32
if errorlevel 1 (
  echo [FAILED] compile error.
  exit /b 1
)
echo [OK] impor_bind_socket.dll rebuilt by gcc.
dir /b impor_bind_socket.dll
endlocal
