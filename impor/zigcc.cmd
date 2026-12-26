@echo off
rem Impor AOT 用的 zig cc 包装：imporc 通过 IMPOR_CC 环境变量调用它。
rem imporc 传的参数形如： <src.c> -o <out.exe> -O2 -std=gnu11 -w -fno-strict-aliasing -Wl,--stack,67108864
rem 直接原样转发给 zig cc（zig 的 lld 认 --stack）。
"D:\tools\zig-x86_64-windows-0.17.1\zig.exe" cc -target x86_64-windows-gnu %*
exit /b %ERRORLEVEL%
