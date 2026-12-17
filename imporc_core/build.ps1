# build.ps1 —— ImporC 核心构建脚本
#
#   .\build.ps1              编译并运行 tests\ 下全部测试
#   .\build.ps1 -Lib         只编静态库 build\impcore.a
#   .\build.ps1 -Gen         先重跑 UCD 表生成器（换 Unicode 版本时才需要）
#   .\build.ps1 -Bench       跑一遍微基准（码位查表 / 字典写入）
#   .\build.ps1 -NoTest      只编 build\imp.exe，不跑 tests\（CI 门禁用）

param(
    [switch]$Lib,
    [switch]$Gen,
    [switch]$Bench,
    [switch]$NoTest,
    [string]$Tcc = ''
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
$OutputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

# tcc 默认取仓库随包分发的那个（相对本脚本解析）。
# 以前这里写死了作者本机的绝对路径：本机跑没事，CI 上一定找不到。
if (-not $Tcc) { $Tcc = Join-Path $root '..\impor\tcc\win32\tcc.exe' }

if ($Gen) {
    Write-Host '[1/4] 重新生成 UCD 表 ...'
    python -X utf8 tools/gen_ucd.py
}

$srcUcd  = 'src/ucd/ucd_tables.c'
$srcCore = @('src/core/imp_unicode.c', 'src/core/imp_hash.c', 'src/core/imp_dict.c', 'src/core/imp_buf.c', 'src/core/imp_list.c', 'src/core/imp_alloc.c', 'src/core/imp_gc.c', 'src/core/imp_obj.c', 'src/core/imp_int.c', 'src/core/imp_set.c', 'src/core/imp_code.c', 'src/core/imp_vm.c', 'src/core/imp_parse.c', 'src/core/imp_cjson.c', 'src/core/imp_cregex.c', 'src/core/imp_ctime.c')
$inc     = @('-I', 'src/ucd', '-I', 'src/core')
$outDir  = 'build'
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
if (-not (Test-Path -LiteralPath $Tcc)) {
    $alt = Get-Command tcc.exe -ErrorAction SilentlyContinue
    if ($alt) { $Tcc = $alt.Source } else { throw '找不到 tcc.exe，用 -Tcc 指定路径' }
}
$cc = $Tcc
Write-Host "[2/4] 编译器：$cc"

if (-not $Lib) {
    # 先把核心编成 .o，再逐个链接测试。
    # 16.6 MB 的 UCD 表只编一次，整轮构建从 8 分钟降到 1 分钟出头。
    Write-Host '[3/4] 编译核心目标文件 ...'
    $objDir = "$outDir/obj"
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    $objs = @()
    foreach ($f in @($srcCore) + @($srcUcd)) {
        $o = "$objDir/" + [IO.Path]::GetFileNameWithoutExtension($f) + '.o'
        $need = $true
        if ((Test-Path -LiteralPath $o) -and ((Get-Item -LiteralPath $o).LastWriteTime -gt (Get-Item -LiteralPath $f).LastWriteTime)) { $need = $false }
        if ($need) {
            & $cc -c @inc $f -o $o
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
    & $cc @inc 'src/cli/imp.c' $linkObjs -o $cliExe
    if ($LASTEXITCODE) { throw '链接 build\imp.exe 失败' }
    Write-Host "  已生成 $cliExe"

    if ($NoTest) {
        # CI 门禁只要 build\imp.exe（后面 parity / error_contract 用它），
        # 单元测试由 native 工作流另行负责，这里不重复跑几分钟。
        Write-Host '[4/4] 跳过测试（-NoTest）' -ForegroundColor Yellow
        exit 0
    }

    Write-Host '[4/4] 链接并运行全部测试 ...'
    $tests = Get-ChildItem -LiteralPath 'tests' -Filter '*.c' | Sort-Object Name
    $failed = @()
    foreach ($t in $tests) {
        $exe = "$outDir/" + $t.BaseName + '.exe'
        & $cc @inc $t.FullName $objs -o $exe
        if ($LASTEXITCODE) { $failed += $t.Name; continue }
        Write-Host "--- $($t.Name) ---"
        & $exe
        if ($LASTEXITCODE) { $failed += $t.Name }
    }
    if ($failed.Count) { Write-Host ("失败：" + ($failed -join ', ')) -ForegroundColor Red; exit 1 }
    Write-Host '构建 + 测试全部通过' -ForegroundColor Green
    exit 0
}

Write-Host '[3/4] 编译静态库 ...'
$objs = @()
foreach ($f in @($srcUcd) + $srcCore) {
    $o = "$outDir/" + [IO.Path]::GetFileNameWithoutExtension($f) + '.o'
    & $cc -c @inc $f -o $o
    if ($LASTEXITCODE) { throw "$f 编译失败" }
    $objs += $o
}
if (Test-Path "$outDir/impcore.a") { Remove-Item "$outDir/impcore.a" -Force }
& $cc -ar rcs "$outDir/impcore.a" $objs
if ($LASTEXITCODE) { throw '打包静态库失败' }
Write-Host "[4/4] 已生成 $outDir/impcore.a" -ForegroundColor Green