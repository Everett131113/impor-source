# build_lsp.ps1 —— 编译原生 LSP（tools\impor_lsp.c + C 核心）
#
# 为什么 LSP 现在要连着核心一起编：2026-12-19 之前编辑器里的诊断是
# front_core.h 那套容错解析自己写的（"未闭合的 {"），没有错误码、
# 措辞也和 imp.exe 不同。现在语法错直接取 imp_compile_set 的结果，
# 于是 LSP 必须链上和 imp.exe 同一份核心目标文件。
#
# 用法：pwsh -File imporc_core\build_lsp.ps1
# 产物：launcher\impor_lsp.exe（x64）
#
# 源码清单不在这里重写一遍：直接读 build.ps1 里的 $srcCore，
# 清单变了这里自动跟上；读不到就报错，不允许两份清单各说各话。

param([switch]$KeepObj)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
$OutputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

$buildPs1 = Join-Path $root 'build.ps1'
$line = Select-String -LiteralPath $buildPs1 -Pattern '^\$srcCore\s*=\s*@\(' | Select-Object -First 1
if (-not $line) { throw "build.ps1 里找不到 `$srcCore 清单，本脚本不猜" }
$srcLine = $line.Line
$srcCore = [regex]::Matches($srcLine, "'([^']+\.c)'") | ForEach-Object { $_.Groups[1].Value }
if (-not $srcCore -or $srcCore.Count -lt 10) { throw "解析 `$srcCore 失败，只拿到 $($srcCore.Count) 个源文件" }

# tcc 查找：仓库里只有 impor\tcc\win32\{tcc.exe, x86_64-win32-tcc.exe}，
# 没有 win64\tcc.exe（那是我本机旧布局会记成的样子）。按 64 位优先三档找，
# 找不到才报错——按单一固定路径写死的话，脚本在这台机器上永远跑不起来。
$cc = $null
foreach ($cand in @('..\impor\tcc\win64\tcc.exe', '..\impor\tcc\win32\x86_64-win32-tcc.exe', '..\impor\tcc\win32\tcc.exe')) {
    $p2 = Join-Path $root $cand
    if (Test-Path -LiteralPath $p2) { $cc = $p2; break }
}
if (-not $cc) { throw "找不到 tcc：试过 impor\tcc\win64\tcc.exe、impor\tcc\win32\x86_64-win32-tcc.exe、impor\tcc\win32\tcc.exe" }

$ucd = 'src/ucd/ucd_tables.c'
if (-not (Test-Path -LiteralPath (Join-Path $root $ucd))) {
    throw "缺少 $ucd（生成文件）。先跑 imporc_core\build.ps1 生成它。"
}

$outDir = Join-Path $root 'build\lspobj'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$inc = @('-I', 'src/ucd', '-I', 'src/core')
$lspC = Join-Path $root '..\tools\impor_lsp.c'
if (-not (Test-Path -LiteralPath $lspC)) { throw "找不到 $lspC" }

# 头文件时间戳参与判断：imp_diag.h 改了而 .c 没改，也必须重编
$hdr = @(Get-ChildItem 'src/core' -Filter *.h) + @(Get-ChildItem '..\tools' -Filter 'front_core.h')
$hdrNewest = ($hdr | Measure-Object -Property LastWriteTime -Maximum).Maximum

$objs = @()
$all = @($ucd) + $srcCore
foreach ($f in $all) {
    $o = Join-Path $outDir ([IO.Path]::GetFileNameWithoutExtension($f) + '.o')
    $need = $true
    if ((Test-Path -LiteralPath $o) -and ((Get-Item -LiteralPath $o).LastWriteTime -gt (Get-Item -LiteralPath $f).LastWriteTime) -and ((Get-Item -LiteralPath $o).LastWriteTime -gt $hdrNewest)) { $need = $false }
    if ($need) {
        & $cc -c @inc $f -o $o
        if ($LASTEXITCODE) { throw "$f 编译失败" }
    }
    $objs += $o
}

$out = Join-Path $root '..\launcher\impor_lsp.exe'
& $cc @inc $lspC @objs -o $out
if ($LASTEXITCODE) { throw "链接 LSP 失败" }

$sz = (Get-Item -LiteralPath $out).Length
$sha = (Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash
Write-Host ("已生成 {0}  {1:N0} 字节  SHA256={2}" -f $out, $sz, $sha) -ForegroundColor Green

if (-not $KeepObj) {
    # 保留 .o 让下次增量编译快；只清掉链接用不到的中间垃圾
}
