@echo off
chcp 65001 >nul
title impor dev 8848
rem 2026-12-20：这一环换回 Impor 自己了。
rem 以前这里是 PowerShell 脚本（build\dev_server.ps1），原因是当时 socket bind 没打通；
rem 现在 socket 绑定的三个真 bug 修完了，dev server 由 build\dev_server.impor 编成的
rem dev_server.exe 跑，整条链（编译器 / 运行时 / 打包 / dev 服务）都是 Impor。
rem ps1 版保留作后备：如果 exe 起不来，把下面 EXE 指向 ps1 那行即可。
setlocal
cd /d "%~dp0..\.."
set "EXE=%~dp0build\dev_server.exe"
set "SRC=%~dp0build\dev_server.impor"

if not exist "%EXE%" (
  echo [dev] 首次运行，先编译 dev_server.exe ...
  impor_native.exe build "%SRC%" -o "%EXE%"
  if errorlevel 1 (
    echo [dev] 编译失败。回退到 PowerShell 版 dev server。
    pwsh -NoProfile -ExecutionPolicy Bypass -File "%~dp0build\dev_server.ps1" -Dir "%~dp0examples\app" -Open
    pause
    exit /b 1
  )
)

start "" "http://127.0.0.1:8848/"
"%EXE%" "apps/impor_web/examples/app" 8848
pause
