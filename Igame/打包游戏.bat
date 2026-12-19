@echo off
rem ASCII-only launcher: cmd reads batch files in the OEM codepage
pwsh -NoProfile -ExecutionPolicy Bypass -File "%~dp0IgamePack.ps1" %*
if errorlevel 1 pause
