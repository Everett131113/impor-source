# build.ps1 —— ImporC 核心构建脚本
#
#   .\build.ps1              编译（默认 64 位）并运行 tests\ 下全部测试
#   .\build.ps1 -Arch 32     旧 32 位基线：产物落 build32\，仍可跑，只留作对照
#   .\build.ps1 -Compiler zig 用 zig cc（clang）编 64 位：诊断严格、带 -O1
#   .\build.ps1 -Lib         只编静态库 <out>\impcore.a
#   .\build.ps1 -Gen         先重跑 UCD 表生成器（换 Unicode 版本时才需要）
#   .\build.ps1 -Bench       跑一遍微基准（码位查表 / 字典写入）
#   .\build.ps1 -NoTest      只编出 imp.exe，不跑 tests\（CI 门禁用）
#
# 为什么默认是 64 位（2026-12-18 改）：
#   以前默认用 impor\tcc\win32\tcc.exe，只出 32 位 i386，一个进程地址空间约 2 GB。
#   实测一个脚本连开 4 个 480 MB 的列表就在第 4 块撞 E1013 —— 长循环累积大容器的
#   用户会先撞墙，再怀疑语言本身。仓库里一直躺着 64 位后端
#   （impor\tcc\win32\x86_64-win32-tcc.exe，155 KB，tcc 0.9.27 x86_64），只是没有
#   构建脚本用它。现在它是默认编译器，产物落原来的 build\，PE machine 断言 0x8664。
#   32 位基线没删：-Arch 32 出 build32\imp.exe，用来复现 2 GB 天花板那组对照数字。

param(
    [switch]$Lib,
    [switch]$Gen,
    [switch]$Bench,
    [switch]$NoTest,
    [string]$Tcc = '',
    # 64 = 默认发行架构；32 = 历史基线，仅对照用
    [ValidateSet(32, 64)]
    [int]$Arch = 64,
    [ValidateSet('tcc', 'zig')]
    [string]$Compiler = 'tcc',
    # zig.exe 路径；不给就自己在 PATH 与 D:\tools\zig* 下找
    [string]$Zig = '',
    # zig 分支的优化级别：O1=默认（编译快）；O2/O3 编译更久，换更快的解释器
    [ValidateSet('O1', 'O2', 'O3')]
    [string]$Opt = 'O1',
    # 额外传给前端（编译与链接都用）的开关，A/B 实验用，例如 -Extra '-flto'
    [string[]]$Extra = @()
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
$OutputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

if ($Arch -eq 64) {
    $outDir = 'build'
    $wantMachine = 0x8664
    $archName = 'x64'
} else {
    $outDir = 'build32'
    $wantMachine = 0x014C
    $archName = 'i386'
}

# ---- 选编译器 ---------------------------------------------------------------
# tcc 默认取仓库随包分发的那个（相对本脚本解析）。
# 以前这里写死了作者本机的绝对路径：本机跑没事，CI 上一定找不到。
if ($Compiler -eq 'zig') {
    if ($Arch -eq 32) { throw 'zig 分支只做 64 位；32 位基线请用 -Arch 32（默认 tcc）' }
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
    $ccExe = $Zig
    # -O1 而不是 -O2：imp_vm.c 是巨型 switch 的解释器循环，-O2 编译时间翻几倍，跑分差不到 5%
    $ccPre = @('cc', '-target', 'x86_64-windows-gnu', "-$Opt", '-Wno-unused-function', '-Wno-unused-variable') + @($Extra)
    $linkArgsFor = { param($main, $objs, $out) $ccPre + @('-I', 'src/ucd', '-I', 'src/core') + @($main) + $objs + @('-o', $out) }
    $ccName = "zig $((& $Zig version) -join ' ') cc（-$Opt）"
} else {
    if (-not $Tcc) {
        # 2026-12-19：64 位改用 impor\tcc\win64\tcc.exe（PE 0x8664，真 64 位驱动）。
        # 旧路径 win32\x86_64-win32-tcc.exe 名字带 x86_64，但二进制是 32 位进程，
        # 只有 2 GB 地址空间，编 ~1 MB 源码会偶发 "memory full (malloc)"。
        $Tcc = if ($Arch -eq 64) { Join-Path $root '..\impor\tcc\win64\tcc.exe' }
                else            { Join-Path $root '..\impor\tcc\win32\tcc.exe' }
    }
    if (-not (Test-Path -LiteralPath $Tcc)) {
        $alt = Get-Command tcc.exe -ErrorAction SilentlyContinue
        if ($alt) { $Tcc = $alt.Source } else { throw "找不到 tcc.exe（$Tcc），用 -Tcc 指定路径" }
    }
    $ccExe = $Tcc
    $ccPre = @()
    # 64 位 tcc 的默认栈只有 1 MB：编译器对 110 KB 源码递归下降会 0xC00000FD。64 MB 够。
    $linkArgsFor = { param($main, $objs, $out)
        $a = @('-I', 'src/ucd', '-I', 'src/core') + @($main) + $objs + @('-o', $out)
        if ($Arch -eq 64) { $a += '-Wl,-stack,67108864' }
        $a
    }
    $ccName = "tcc $archName（$([IO.Path]::GetFileName($ccExe))）"
}

# 静态库打包：tcc 用 `tcc -ar`，zig 用 `zig ar`。两者 CLI 形状一致，前缀不同。
if ($Compiler -eq 'zig') { $arExe = $Zig;  $arPre = @('ar') }
else                     { $arExe = $ccExe; $arPre = @('-ar') }

if ($Gen) {
    Write-Host '[1/4] 重新生成 UCD 表 ...'
    python -X utf8 tools/gen_ucd.py
}

$srcUcd  = 'src/ucd/ucd_tables.c'
$srcCore = @('src/core/imp_unicode.c', 'src/core/imp_hash.c', 'src/core/imp_dict.c', 'src/core/imp_buf.c', 'src/core/imp_list.c', 'src/core/imp_alloc.c', 'src/core/imp_gc.c', 'src/core/imp_obj.c', 'src/core/imp_int.c', 'src/core/imp_set.c', 'src/core/imp_code.c', 'src/core/imp_vm.c', 'src/core/imp_thread.c', 'src/core/imp_parse.c', 'src/core/imp_diag.c', 'src/core/imp_catalog.c', 'src/core/imp_cjson.c', 'src/core/imp_jsonast.c', 'src/core/imp_cregex.c', 'src/core/imp_ctime.c', 'src/core/imp_ffi.c', 'src/core/imp_bi_pack.c')
$inc     = @('-I', 'src/ucd', '-I', 'src/core')
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# ucd_tables.c 是生成文件（约 16.6 MB，被 .gitignore 排除），clone 之后并不存在。
# 它只能由 tools\gen_ucd.py 读 CPython 的 unicodedata 导出——这是整个仓库唯一
# 一处"构建期需要 Python、运行期完全不需要"的地方。以前这里只有一句
# "先跑 -Gen"，而 -Gen 的文档语气像可选步骤，于是新人 clone 完直接撞墙。
if (-not (Test-Path -LiteralPath $srcUcd)) {
    Write-Host "[!] $srcUcd 不存在。" -ForegroundColor Yellow
    Write-Host "    它是生成文件（约 16.6 MB，被 .gitignore 排除），clone 后本来就没有。"
    Write-Host "    生成它需要 Python 3.10+，脚本读 CPython 的 unicodedata 拿 Unicode 15.1.0 的表。"
    $py = Get-Command python -ErrorAction SilentlyContinue
    if (-not $py) {
        throw @"
没有找到 python，$srcUcd 无法生成。

两条路，任选其一：
  1. 装 Python 3.10+ 后重跑 .\build.ps1 —— 会自动生成，约 20 秒，只需一次。
  2. 在一台有 Python 的机器上跑 python -X utf8 tools\gen_ucd.py，
     把生成的 src\ucd\ucd_tables.c 与 ucd_tables.h 拷到本目录同名位置。

（Python 只在生成这张表时需要；编出来的 imp.exe 不依赖它。）
"@
    }
    Write-Host "    找到 $($py.Source)，自动生成 ..."
    & python -X utf8 tools/gen_ucd.py
    if ($LASTEXITCODE -ne 0) { throw "gen_ucd.py 失败（退出码 $LASTEXITCODE）" }
    if (-not (Test-Path -LiteralPath $srcUcd)) { throw "gen_ucd.py 跑完但没产出 $srcUcd" }
    Write-Host "    已生成。" -ForegroundColor Green
}

Write-Host "[2/4] 编译器：$ccName  →  产物目录 $outDir\（$archName）"

# 产物 PE 头断言：架构不对就当场失败，而不是等用户跑到 2 GB 才撞 E1013。
function Assert-Pe([string]$exe, [int]$want) {
    $b = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $exe))
    $peOff = [BitConverter]::ToInt32($b, 0x3C)
    $machine = [BitConverter]::ToUInt16($b, $peOff + 4)
    $name = switch ($machine) { 0x8664 { 'x64' } 0x014C { 'i386' } default { ('0x{0:X4}' -f $machine) } }
    Write-Host ("  {0}  {1:N0} 字节  PE machine=0x{2:X4}（{3}）" -f $exe, $b.Length, $machine, $name)
    if ($machine -ne $want) {
        throw "产物架构不对：$exe 是 $name（0x$(('{0:X4}' -f $machine))），本架构要求 $archName（0x$(('{0:X4}' -f $want))）"
    }
}

if (-not $Lib) {
    # 先把核心编成 .o，再逐个链接测试。
    # 16.6 MB 的 UCD 表只编一次，整轮构建从 8 分钟降到 1 分钟出头。
    Write-Host '[3/4] 编译核心目标文件 ...'
# obj 目录按「架构 + 编译器」分开：tcc 与 zig 产出的 .o 不能互相链，
# 混在一个目录里会命中增量检查（.o 比源码新就跳过编译）然后链出旧对象/直接链接失败。
$objTag = if ($Compiler -eq 'zig') { 'obj-zig' } else { 'obj' }
$objDir = "$outDir/$objTag"
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    # 2026-12-19：编译器换了但 obj 不清，增量检查只比 .c 时间戳，会静默复用旧驱动编的 .o。
    # tcc win32（32 位驱动，2 GB）与 tcc win64（真 64 位驱动）编出的 .o 链接后哈希不同，
    # 同一份源码因此会产出两个不同的 imp.exe（实测 E95B3979… 与 4D0E0257…，大小都是 10,493,440）。
    # 把编译器身份钉进 obj 目录的 stamp 文件，身份变了就整体清空。
    $stampPath = Join-Path $objDir '.cc-stamp'
    $ccHash = try { (Get-FileHash -LiteralPath $ccExe -Algorithm SHA256).Hash } catch { 'nohash' }
    $ccId = "$ccExe|$ccHash|$Compiler"
    $oldId = if (Test-Path -LiteralPath $stampPath) { (Get-Content -LiteralPath $stampPath -Raw).Trim() } else { '' }
    if ($oldId -ne $ccId) {
        if ($oldId) {
            Write-Host "    编译器身份变了（$($oldId.Split('|')[0]) → $ccExe），清空 $objDir 以免复用旧 .o" -ForegroundColor Yellow
        }
        Get-ChildItem -LiteralPath $objDir -Filter '*.o' -ErrorAction SilentlyContinue | Remove-Item -Force
        Set-Content -LiteralPath $stampPath -Value $ccId -NoNewline
    }
    $objs = @()
    # 2026-12-22：增量检查以前只比 .c 和 .o 的时间戳，改了头文件（比如给 ImpChunk 加字段、
    # 给 opcode 枚举加值）不会触发重编，于是不同 TU 拿着两份不同的结构体布局链接在一起——
    # 现象是「字段值莫名其妙变成 0x10000」和随机崩溃，查了很久才发现是旧 .o。
    # 这里把手头所有 .h 的最晚修改时间也算进依赖：任何一个头文件比 .o 新就重编该 .o。
    $hdrNewest = Get-ChildItem -LiteralPath 'src/core', 'src/ucd', 'src/cli' -Filter '*.h' -ErrorAction SilentlyContinue |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1
    foreach ($f in @($srcCore) + @($srcUcd)) {
        $o = "$objDir/" + [IO.Path]::GetFileNameWithoutExtension($f) + '.o'
        $need = $true
        if (Test-Path -LiteralPath $o) {
            $need = $false
            $oT = (Get-Item -LiteralPath $o).LastWriteTime
            if ($oT -lt (Get-Item -LiteralPath $f).LastWriteTime) { $need = $true }
            if ($hdrNewest -and $oT -lt $hdrNewest.LastWriteTime) { $need = $true }
        }
        if ($need) {
            & $ccExe @ccPre -c @inc $f -o $o
            if ($LASTEXITCODE) { throw "$f 编译失败" }
        }
        $objs += $o
    }

    # imp.exe（命令行入口 src/cli/imp.c）以前完全不在这个脚本里 —— 只能手工链，
    # 于是 build\imp.exe 常年停在上一个版本：改了 C 核心，跑 conformance 却还在
    # 用旧 exe，得到的"通过"是假的。这里一并编出来，顺手把 obj 里历史遗留的
    # imp.o（同一份 main）剔掉，否则会撞 'main' defined twice。
    $linkObjs = @($objs | Where-Object { [IO.Path]::GetFileNameWithoutExtension($_) -ne 'imp' })
    $cliExe = "$outDir/imp.exe"
    & $ccExe (& $linkArgsFor 'src/cli/imp.c' $linkObjs $cliExe)
    if ($LASTEXITCODE) { throw "链接 $cliExe 失败" }
    Assert-Pe $cliExe $wantMachine

    if ($NoTest) {
        # CI 门禁只要 imp.exe（后面 parity / error_contract 用它），
        # 单元测试由 native 工作流另行负责，这里不重复跑几分钟。
        Write-Host '[4/4] 跳过测试（-NoTest）' -ForegroundColor Yellow
        exit 0
    }

    Write-Host '[4/4] 链接并运行全部测试 ...'
    $tests = Get-ChildItem -LiteralPath 'tests' -Filter '*.c' | Sort-Object Name
    $failed = @()
    foreach ($t in $tests) {
        $exe = "$outDir/" + $t.BaseName + '.exe'
        & $ccExe (& $linkArgsFor $t.FullName $objs $exe)
        if ($LASTEXITCODE) { $failed += $t.Name; continue }
        Write-Host "--- $($t.Name) ---"
        & $exe
        if ($LASTEXITCODE) { $failed += $t.Name }
    }
    if ($failed.Count) { Write-Host ("失败：" + ($failed -join ', ')) -ForegroundColor Red; exit 1 }
    Write-Host "构建 + 测试全部通过（$archName）" -ForegroundColor Green
    exit 0
}

Write-Host '[3/4] 编译静态库 ...'
$objs = @()
foreach ($f in @($srcUcd) + $srcCore) {
    $o = "$outDir/" + [IO.Path]::GetFileNameWithoutExtension($f) + '.o'
    & $ccExe @ccPre -c @inc $f -o $o
    if ($LASTEXITCODE) { throw "$f 编译失败" }
    $objs += $o
}
if (Test-Path "$outDir/impcore.a") { Remove-Item "$outDir/impcore.a" -Force }
& $arExe $arPre rcs "$outDir/impcore.a" $objs
if ($LASTEXITCODE) { throw '打包静态库失败' }
Write-Host "[4/4] 已生成 $outDir/impcore.a（$archName）" -ForegroundColor Green
