# build64.ps1 —— ImporC 核心 · 64 位构建（PE machine 0x8664）
#
#   .\build64.ps1                       用随包 x86_64 tcc 编 build64\imp.exe 并跑 tests\
#   .\build64.ps1 -NoTest               只编 build64\imp.exe
#   .\build64.ps1 -Compiler zig         换 zig cc（clang）编：诊断严格、能 -O1
#   .\build64.ps1 -Compiler zig -Zig C:\path\to\zig.exe
#
# 为什么要有这个脚本：
#   默认 tcc.exe 只出 32 位 i386，地址空间约 2 GB —— 实测一个脚本连开 4 个 480 MB 的
#   列表就在第 4 块撞 E1013。仓库里其实一直躺着一个 `x86_64-win32-tcc.exe`
#   （155 KB，tcc 0.9.27 x86_64），只是没人用它编核心。这里把它接上。
#
#   两个 64 位选择：
#     tcc（默认）：0.15 MB，随包分发，秒级编译，不优化；
#     zig cc   ：自带 clang + lld，能 -O1，诊断严格（32 位 tcc 放过的问题它当场报，
#                比如 cjson 里 `dump_str(...) ? 1 : 0` 这种 void 当 int 用）。
#
# 产物与 32 位构建完全隔离：build64\ 与 build\ 互不覆盖，32 位基线随时可回退。

param(
    [switch]$NoTest,
    [ValidateSet('tcc', 'zig')]
    [string]$Compiler = 'tcc',
    [string]$Zig = ''
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
$OutputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

$srcUcd  = 'src/ucd/ucd_tables.c'
$srcCore = @('src/core/imp_unicode.c', 'src/core/imp_hash.c', 'src/core/imp_dict.c', 'src/core/imp_buf.c', 'src/core/imp_list.c', 'src/core/imp_alloc.c', 'src/core/imp_gc.c', 'src/core/imp_obj.c', 'src/core/imp_int.c', 'src/core/imp_set.c', 'src/core/imp_code.c', 'src/core/imp_vm.c', 'src/core/imp_parse.c', 'src/core/imp_cjson.c', 'src/core/imp_cregex.c', 'src/core/imp_ctime.c')
$inc     = @('-I', 'src/ucd', '-I', 'src/core')
$outDir  = 'build64'
$objDir  = "$outDir/obj"
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

if (-not (Test-Path -LiteralPath $srcUcd)) {
    throw "缺少 $srcUcd（生成文件，被 .gitignore 排除）。先跑一次 .\build.ps1 或 python -X utf8 tools\gen_ucd.py 生成。"
}

if ($Compiler -eq 'tcc') {
    $cc = Join-Path $root '..\impor\tcc\win32\x86_64-win32-tcc.exe'
    if (-not (Test-Path -LiteralPath $cc)) { throw "找不到 $cc" }
    $objArgs = { param($f, $o) @('-c') + $inc + @($f, '-o', $o) }
    $linkArgs = { param($main, $objs, $out) $inc + @($main) + $objs + @('-o', $out, '-Wl,-stack,67108864') }
    $ccName = "tcc x86_64 ($((& $cc -v) -join ' '))"
} else {
    if (-not $Zig) {
        $cmd = Get-Command zig -ErrorAction SilentlyContinue
        if ($cmd) {
            $Zig = $cmd.Source
        } else {
            $cand = @(Get-ChildItem -Path 'D:\tools' -Directory -Filter 'zig*' -ErrorAction SilentlyContinue |
                      ForEach-Object { Join-Path $_.FullName 'zig.exe' } |
                      Where-Object { Test-Path -LiteralPath $_ })
            if ($cand.Count) { $Zig = $cand[0] }
        }
    }
    if (-not $Zig -or -not (Test-Path -LiteralPath $Zig)) {
        throw '找不到 zig.exe。去 https://ziglang.org/download/ 下 x86_64-windows 的 zip，解压后用 -Zig 指定。'
    }
    $cc = $Zig
    # -O1 而不是 -O2：imp_vm.c 是巨型 switch 的解释器循环，-O2 编译时间翻几倍，跑分差不到 5%
    $base = @('cc', '-target', 'x86_64-windows-gnu', '-O1', '-Wno-unused-function', '-Wno-unused-variable')
    $objArgs = { param($f, $o) $base + @('-c') + $inc + @($f, '-o', $o) }
    $linkArgs = { param($main, $objs, $out) $base + $inc + @($main) + $objs + @('-o', $out) }
    $ccName = "zig $((& $Zig version) -join ' ') cc"
}

Write-Host "[1/4] 编译器：$ccName"

Write-Host '[2/4] 编译核心目标文件（x86_64）...'
$objs = @()
foreach ($f in @($srcCore) + @($srcUcd)) {
    $o = "$objDir/" + [IO.Path]::GetFileNameWithoutExtension($f) + '.o'
    $need = $true
    if ((Test-Path -LiteralPath $o) -and ((Get-Item -LiteralPath $o).LastWriteTime -gt (Get-Item -LiteralPath $f).LastWriteTime)) { $need = $false }
    if ($need) {
        $t0 = Get-Date
        & $cc (& $objArgs $f $o)
        if ($LASTEXITCODE) { throw "$f 编译失败" }
        Write-Host ("  {0}  {1:N1}s" -f [IO.Path]::GetFileName($f), ((Get-Date) - $t0).TotalSeconds)
    }
    $objs += $o
}

$linkObjs = @($objs | Where-Object { [IO.Path]::GetFileNameWithoutExtension($_) -ne 'imp' })
$cliExe = "$outDir/imp.exe"
Write-Host '[3/4] 链接 build64\imp.exe ...'
& $cc (& $linkArgs 'src/cli/imp.c' $linkObjs $cliExe)
if ($LASTEXITCODE) { throw '链接 build64\imp.exe 失败' }

$b = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $cliExe))
$peOff = [BitConverter]::ToInt32($b, 0x3C)
$machine = [BitConverter]::ToUInt16($b, $peOff + 4)
$arch = switch ($machine) { 0x8664 { 'x64' } 0x014C { 'i386（32 位，不对）' } default { ('0x{0:X4}' -f $machine) } }
Write-Host ("  已生成 {0}  {1:N0} 字节  PE machine=0x{2:X4}（{3}）" -f $cliExe, $b.Length, $machine, $arch)
if ($machine -ne 0x8664) { throw '产物不是 x64，检查编译器与参数' }

if ($NoTest) {
    Write-Host '[4/4] 跳过测试（-NoTest）'
    exit 0
}

Write-Host '[4/4] 链接并运行全部测试 ...'
$tests = Get-ChildItem -LiteralPath 'tests' -Filter '*.c' | Sort-Object Name
$failed = @()
foreach ($t in $tests) {
    $exe = "$outDir/" + $t.BaseName + '.exe'
    & $cc (& $linkArgs $t.FullName $objs $exe)
    if ($LASTEXITCODE) { $failed += $t.Name; continue }
    Write-Host "--- $($t.Name) ---"
    & $exe
    if ($LASTEXITCODE) { $failed += $t.Name }
}
if ($failed.Count) { Write-Host ("失败：" + ($failed -join ', ')) -ForegroundColor Red; exit 1 }
Write-Host '构建 + 测试全部通过（64 位）' -ForegroundColor Green
exit 0
