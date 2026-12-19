@echo off
rem ImporWorkAI 统一测试入口（双击即跑）
setlocal
set "HERE=%~dp0"
where pwsh >nul 2>nul
if %ERRORLEVEL%==0 (
    pwsh -NoProfile -ExecutionPolicy Bypass -File "%HERE%run_tests.ps1" %*
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%run_tests.ps1" %*
)
set "CODE=%ERRORLEVEL%"
echo.
if "%CODE%"=="0" (echo 回归通过) else (echo 回归失败，退出码 %CODE%)
pause
exit /b %CODE%