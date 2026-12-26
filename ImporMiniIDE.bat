@echo off
rem Impor Mini IDE -- IDLE-style Shell + editor (English UI)
rem Starts with pythonw so no console window stays behind.
setlocal
set "HERE=%~dp0"
set "PY="
if exist "%HERE%launcher\impor_python.txt" set /p PY=<"%HERE%launcher\impor_python.txt"
if not defined PY set "PY=pythonw.exe"
if not exist "%PY%" set "PY=pythonw.exe"
start "" "%PY%" "%HERE%ImporMiniIDE.py" %*
endlocal
