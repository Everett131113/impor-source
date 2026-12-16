@echo off
chcp 65001 >nul
title 修复 Impor 在 Markdown 里的语法高亮
echo.
node "%~dp0patch_md.js"
echo.
echo 如果上面显示"已经打过补丁"，说明现在是好的。
echo 如果显示"补丁已写入"，请把 VS Code 完全关掉再打开。
echo.
pause