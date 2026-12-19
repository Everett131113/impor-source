@echo off
chcp 65001 >nul
cd /d "%~dp0"
rem IAI launcher - explain an Impor script
rem Usage: drag a .impor file onto this bat, or: IAI.bat script.impor
"%~dp0ImporPortable.exe" run "%~dp0IAI.impor" %*
pause
