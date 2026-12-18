<#
.SYNOPSIS
    打一个能脱离仓库独立运行的 Impor 编译器包。

.DESCRIPTION
    把 impor\imporc.exe + impor\c_runtime.c + impor\tcc + impor\std 收进一个文件夹，
    压缩成 zip。目标机解压后即可编译 Impor 源码，不需要仓库、不需要 Python、
    不需要 Visual Studio。

    打完会做四道检查：
      ① 必需文件齐全（exe / c_runtime.c / tcc 的两个 exe）
      ② 打包目录里没有 .impor 源码泄漏（除 std）
      ③ 在隔离目录 + 裸 PATH 下真编一个 hello，产物能跑
      ④ 记录每个文件的 SHA-256

.PARAMETER Out
    输出目录，默认 <仓库>\dist

.PARAMETER Version
    版本号，默认从 impor\version.py 之外取仓库版本；偷懒就写死。

.EXAMPLE
    pwsh -File tools\pack_compiler.ps1
    pwsh -File tools\pack_compiler.ps1 -Version 5.17.1 -Out D:\out

.NOTES
    需要 PowerShell 7（pwsh）。5.1 会在 here-string 与 -Encoding utf8BOM 上报错。
#>
[CmdletBinding()]
param(
    [string]$Out = "",
    [string]$Version = "5.17.1",
    [string]$Contact = "Impor 作者 · 微信/邮箱待填",
    [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"
$PSNativeCommandArgumentPassing = "Standard"

$RepoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($Out)) { $Out = Join-Path $RepoRoot "dist" }
if (-not (Test-Path -LiteralPath $Out)) { New-Item -ItemType Directory -Path $Out -Force | Out-Null }

$SrcExe = Join-Path $RepoRoot "impor\imporc.exe"
$SrcRt  = Join-Path $RepoRoot "impor\c_runtime.c"
$SrcTcc = Join-Path $RepoRoot "impor\tcc"
$SrcStd = Join-Path $RepoRoot "impor\std"

Write-Host "=== 打 Impor 编译器独立包 ===" -ForegroundColor Cyan
Write-Host "  仓库    : $RepoRoot"
Write-Host "  版本    : $Version"
Write-Host ""

# ---------- 检查 ① 必需文件 ----------
$missing = @()
foreach ($p in @($SrcExe, $SrcRt, $SrcTcc, $SrcStd)) {
    if (-not (Test-Path -LiteralPath $p)) { $missing += $p }
}
if ($missing.Count -gt 0) {
    Write-Host "[失败] 缺这些必需项：" -ForegroundColor Red
    $missing | ForEach-Object { Write-Host "        $_" }
    exit 1
}
foreach ($t in @("tcc\win32\x86_64-win32-tcc.exe", "tcc\win32\tcc.exe", "tcc\win32\libtcc.dll")) {
    $p = Join-Path $SrcTcc ($t -replace '^tcc\\', '')
    if (-not (Test-Path -LiteralPath $p)) { Write-Host "[失败] tcc 里缺 $t" -ForegroundColor Red; exit 1 }
}

# 架构断言：2026-12-18 起发行架构就是 64 位。
# imporc.exe 自己必须是 x64；它编出来的产物也必须是 x64（见下面检查 ③）。
# 读到 PE machine 不对就直接失败——不要让用户拿到一个撞 2 GB 天花板的包。
function Get-PeMachine([string]$exe) {
    $b = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $exe))
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    return [BitConverter]::ToUInt16($b, $pe + 4)
}
function Format-Machine([int]$m) {
    switch ($m) { 0x8664 { 'x64' } 0x014C { 'i386' } default { ('0x{0:X4}' -f $m) } }
}
$exeMachine = Get-PeMachine $SrcExe
if ($exeMachine -ne 0x8664) {
    Write-Host ("[失败] imporc.exe 不是 x64：PE machine=0x{0:X4}（{1}）。发行架构必须是 64 位。" -f $exeMachine, (Format-Machine $exeMachine)) -ForegroundColor Red
    exit 1
}

# ---------- 组装 ----------
$Stamp  = Get-Date -Format "yyyyMMdd-HHmmss"
$Stage  = Join-Path $env:TEMP "imporc-pack-$Stamp"
$Run    = Join-Path $env:TEMP "imporc-packrun-$Stamp"
New-Item -ItemType Directory -Path $Stage -Force | Out-Null

Copy-Item -LiteralPath $SrcExe -Destination (Join-Path $Stage "imporc.exe")
Copy-Item -LiteralPath $SrcRt  -Destination (Join-Path $Stage "c_runtime.c")
Copy-Item -LiteralPath $SrcTcc -Destination (Join-Path $Stage "tcc") -Recurse
# std 放进 impor\ 子目录：imporc 的 import 搜索链里有 <exe目录>/impor/<模块>
New-Item -ItemType Directory -Path (Join-Path $Stage "impor") -Force | Out-Null
Copy-Item -LiteralPath $SrcStd -Destination (Join-Path $Stage "impor\std") -Recurse

# ---------- README（UTF-8 带 BOM：目标机可能是 Win7 老记事本） ----------
$readme = @"
============================================================
 Impor 编译器 · 独立版 v$Version
============================================================

这是什么
--------
不用安装、不用 Python、不用 Visual Studio 的 Impor 编译器。
拷到任意 Windows 机器，解压就能把 Impor 源码编译成 exe。

编译器本身是用 Impor 写的（自举），跑起来只需要系统自带的
msvcrt.dll 和 kernel32.dll。

产物是 64 位 exe（PE x86-64），所以目标机要是 64 位 Windows。
为什么不做 32 位：32 位进程只有 2 GB 地址空间，装大列表/大文件时
会先撞内存墙。


怎么用
------
1. 打开命令提示符（Win+R，输入 cmd，回车）
2. 切到本文件夹（把路径换成你解压出来的位置）：
       cd /d D:\imporc
3. 编译你的脚本：
       imporc.exe build 我的程序.impor -o 我的程序.exe
4. 双击 我的程序.exe

产物是单个 exe。拿到别的 Windows 机器上直接双击就能跑，
那台机器上不需要装 Impor、不需要 Python、不需要 .NET。

命令还可以这么用：
       imporc.exe check 我的程序.impor      只做语法检查，不生成文件
       imporc.exe version                   看版本


文件夹里都是什么
----------------
  imporc.exe      编译器本体
  c_runtime.c     Impor 的 C 运行库。编译时会被拼进你的产物里，
                  所以不能删，也不要改。
  tcc\            随包的 C 编译器（Tiny C Compiler 0.9.27）。
                  imporc 先转成 C，再用它编成 exe。
  impor\std\      Impor 标准库。脚本里写 import std/algo 之类会用到。


常见问题
--------
Q: 双击 imporc.exe，窗口闪一下就没了
A: 它是命令行程序，要在命令提示符里用，不是双击运行的。

Q: 提示「找不到编译器运行库 c_runtime.c」
A: imporc.exe 被单独拷走了。它必须和 c_runtime.c、tcc\ 待在同一个文件夹里。
   编译器不是单个文件就能跑的——报错信息里会告诉你它在找哪个路径。

Q: 杀毒软件报警 / 双击提示「未知发布者」
A: tcc.exe 是一个 C 编译器，会被某些杀软误报，这是它的老问题，不是病毒。
   这个包没有买代码签名证书，所以 Windows 可能提示「未知发布者」。

Q: 中文路径能编译吗
A: 能。路径按 UTF-8 处理。

Q: 编出来的 exe 有点大（约 400 KB）
A: 里面包含完整的 Impor 运行时（字符串、数组、字典、GC、异常）。
   换来的是产物不需要任何外部依赖。


联系
----
  $Contact
"@
$readmePath = Join-Path $Stage "读我.txt"
[System.IO.File]::WriteAllText($readmePath, $readme, (New-Object System.Text.UTF8Encoding($true)))

# ---------- 检查 ② 不该有源码泄漏 ----------
$leak = Get-ChildItem -LiteralPath $Stage -Recurse -Filter *.impor -File |
        Where-Object { $_.FullName -notmatch '\\impor\\std\\' }
if ($leak) {
    Write-Host "[失败] 打包目录里有不该出现的 .impor 源码：" -ForegroundColor Red
    $leak | ForEach-Object { Write-Host "        $($_.FullName.Replace($Stage, ''))" }
    exit 1
}

# ---------- 检查 ③ 隔离目录 + 裸 PATH 真编一次 ----------
Write-Host "[1/3] 隔离试跑 ..." -NoNewline
New-Item -ItemType Directory -Path $Run -Force | Out-Null
Copy-Item -Path (Join-Path $Stage "*") -Destination $Run -Recurse
$hello = Join-Path $Run "hello.impor"
@'
def add(a, b)
    return a + b

print("pack ok: " + to_str(add(20, 22)))
'@ | Set-Content -LiteralPath $hello -Encoding UTF8

$oldPath = $env:PATH
$oldLoc  = Get-Location
try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Push-Location $Run
    $out1 = & (Join-Path $Run "imporc.exe") build $hello -o (Join-Path $Run "hello.exe") 2>&1
    $code = $LASTEXITCODE
    Pop-Location
} finally {
    $env:PATH = $oldPath
}

$helloExe = Join-Path $Run "hello.exe"
if ($code -ne 0 -or -not (Test-Path -LiteralPath $helloExe)) {
    Write-Host " 失败" -ForegroundColor Red
    Write-Host "        编译器输出：$($out1 -join ' | ')" -ForegroundColor Red
    Write-Host "        （隔离目录保留在 $Run 供排查）" -ForegroundColor Yellow
    exit 1
}
$runOut = & $helloExe 2>&1
if ($runOut -notmatch "pack ok: 42") {
    Write-Host " 产物能编但跑不对：$runOut" -ForegroundColor Red
    exit 1
}
# 发行架构断言：这个包编出来的东西必须是 x64。
# imporc 的 cc_cmd 只要发现随包 x86_64 tcc 就直接调它（bootstrap\imporc.impor 的
# cc_cmd），所以这里正常就是 0x8664；一旦有人改坏了选择顺序，这一步会当场红。
$helloMachine = Get-PeMachine $helloExe
if ($helloMachine -ne 0x8664) {
    Write-Host (" 失败：产物不是 x64（PE machine=0x{0:X4} {1}）—— 发行包必须编 64 位" -f $helloMachine, (Format-Machine $helloMachine)) -ForegroundColor Red
    exit 1
}
Write-Host (" 通过（编出 {0:N0} 字节，PE {1}，输出正常）" -f (Get-Item $helloExe).Length, (Format-Machine $helloMachine)) -ForegroundColor Green

# ---------- 压缩 ----------
Write-Host "[2/3] 压缩 ..." -NoNewline
$zipName = "Impor编译器-独立版-$Version.zip"
$zipPath = Join-Path $Out $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
$inner = Join-Path $env:TEMP "imporc-inner-$Stamp"
if (Test-Path -LiteralPath $inner) { Remove-Item -LiteralPath $inner -Recurse -Force }
New-Item -ItemType Directory -Path $inner -Force | Out-Null
$packDir = Join-Path $inner "Impor编译器-$Version"
New-Item -ItemType Directory -Path $packDir -Force | Out-Null
Copy-Item -Path (Join-Path $Stage "*") -Destination $packDir -Recurse
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($inner, $zipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)
Write-Host " 完成" -ForegroundColor Green

# ---------- 检查 ④ 哈希 ----------
Write-Host "[3/3] 校验 ..." -NoNewline
$sha = [System.Security.Cryptography.SHA256]::Create()
function Get-Sha256([string]$p) {
    $fs = [System.IO.File]::OpenRead($p)
    try { return (($sha.ComputeHash($fs) | ForEach-Object { $_.ToString('x2') }) -join '') }
    finally { $fs.Close() }
}
$exeHash = Get-Sha256 (Join-Path $Stage "imporc.exe")
$zipHash = Get-Sha256 $zipPath
Write-Host " 完成" -ForegroundColor Green

# ---------- 汇报 ----------
$zipSize = (Get-Item -LiteralPath $zipPath).Length
$fileCnt = (Get-ChildItem -LiteralPath $Stage -Recurse -File | Measure-Object).Count
$rawSize = (Get-ChildItem -LiteralPath $Stage -Recurse -File | Measure-Object -Property Length -Sum).Sum

Write-Host ""
Write-Host "==============================================" -ForegroundColor Cyan
Write-Host "  包路径   : $zipPath"
Write-Host ("  包大小   : {0:N0} 字节（解压后 {1:N2} MB / {2} 文件）" -f $zipSize, ($rawSize/1MB), $fileCnt)
Write-Host ("  imporc   : {0:N0} 字节（PE {1}）" -f (Get-Item -LiteralPath (Join-Path $Stage "imporc.exe")).Length, (Format-Machine $exeMachine))
Write-Host "  产物架构 : x64（包里自带 x86_64 tcc，解压即编 64 位 exe）"
Write-Host "  exe 哈希 : $exeHash"
Write-Host "  包哈希   : $zipHash"
Write-Host "==============================================" -ForegroundColor Cyan
Write-Host ""
Write-Host "提醒：这个包没有代码签名，目标机首次运行可能提示「未知发布者」。"
Write-Host "      分发前请确认真实用户能接受这个提示，或补买证书签名。"

if (-not $KeepTemp) {
    foreach ($d in @($Stage, $Run, $inner)) {
        if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
    }
}
