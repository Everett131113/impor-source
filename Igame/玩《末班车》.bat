@echo off
chcp 65001 >nul
cd /d "%~dp0"
py -3.11 -X utf8 "C:\Users\41482\Desktop\Impor_Master_Files\Igame\launch_game.py" "games\lasttrain\lasttrain.impor"
if errorlevel 2 pause
exit /b 0
