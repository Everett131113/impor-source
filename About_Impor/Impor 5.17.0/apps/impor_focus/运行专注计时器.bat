@echo off
cd /d "%~dp0"
rem 5.17.11：改走纯 Impor 原生 CLI，不再调用 Impor.py（无 CPython）
"..\..\impor_native.exe" run focus.impor
if errorlevel 1 pause
