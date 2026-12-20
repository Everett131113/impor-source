# check_catalog_drift.ps1 —— 错误码四方对账（CI 闸门）
#
# 四个地方各有一份「码」的说法，历史上它们从来没对齐过：
#   ① imporc_core\src\core\*.c   代码真正会报出来的码（字面量）
#   ② imp --dump-catalog          编译进二进制的码表（真源）
#   ③ docs\errors.md              给人看的文档（应该 = ②）
#   ④ bootstrap\imporc.impor      自举侧（落后于原生，只做报告不判失败）
#
# 判失败的只有两种：
#   A. 源码里报了某个码，但码表里没有 → 模型收到一个查不到解释的码
#   B. 码表里有条目的 match 在源码里找不到 → 文案已经改了，表烂了
#
# 用法：pwsh -File tools\check_catalog_drift.ps1

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$imp  = Join-Path $root 'imporc_core\build\imp.exe'
if (-not (Test-Path -LiteralPath $imp)) { throw "找不到 $imp" }

$srcCodes = @{}
Get-ChildItem -LiteralPath (Join-Path $root 'imporc_core\src\core') -Filter '*.c' |
    ForEach-Object {
        Select-String -LiteralPath $_.FullName -Pattern '"E\d{4}"' -AllMatches |
            ForEach-Object { $_.Matches.Value.Trim('"') } |
            ForEach-Object { $srcCodes[$_] = $true }
    }

$raw = & $imp --dump-catalog
$cat = ($raw -join "`n") | ConvertFrom-Json
$catCodes = @{}
$matches = @()
foreach ($e in $cat.entries) {
    $catCodes[$e.code] = $true
    if ($e.match) { $matches += $e.match }
}

$docPath = Join-Path $root 'docs\errors.md'
$docCodes = @{}
if (Test-Path -LiteralPath $docPath) {
    Select-String -LiteralPath $docPath -Pattern 'E\d{4}' -AllMatches |
        ForEach-Object { $_.Matches.Value } | ForEach-Object { $docCodes[$_] = $true }
}

$bootPath = Join-Path $root 'bootstrap\imporc.impor'
$bootCodes = @{}
if (Test-Path -LiteralPath $bootPath) {
    # 只认「发射点」，不认普通提及：之前这里是全文 grep E\d{4}，把注释、码表映射表、
    # 甚至别的码旁证都算进来了——于是把某个出口的码改错，闸门照样绿（实测过）。
    # 发射点的形态只有 mi_err / mi_errwf / mi_err_at / mi_err_code_at / mi_err_code。
    Select-String -LiteralPath $bootPath -Pattern 'mi_err[a-z_]*\([^)\r\n]*"(E\d{4})"' -AllMatches |
        ForEach-Object { $_.Matches } |
        ForEach-Object { $bootCodes[$_.Groups[1].Value] = $true }
}

$fail = @()

# A. 源码报了、表里没有
$undefined = @($srcCodes.Keys | Where-Object { -not $catCodes.ContainsKey($_) } | Sort-Object)
if ($undefined.Count) { $fail += "源码里报了但码表没有：$($undefined -join ', ')" }

# B. 表里有条目，但源码里搜不到这条文案（文案改了没同步表）
$parseSrc = Get-Content -LiteralPath (Join-Path $root 'imporc_core\src\core\imp_parse.c') -Raw -Encoding UTF8
$stale = @()
foreach ($m in $matches) {
    if ($m.Length -lt 4) { continue }
    if ($parseSrc.IndexOf($m, [StringComparison]::Ordinal) -lt 0) { $stale += $m }
}
if ($stale.Count) { $fail += "码表里有、源码里搜不到的文案：$($stale -join ' / ')" }

# 文档与表必须一致（文档是生成的，不一致说明忘了重建）
$docOnly = @($docCodes.Keys | Where-Object { -not $catCodes.ContainsKey($_) } | Sort-Object)
$catOnly = @($catCodes.Keys | Where-Object { -not $docCodes.ContainsKey($_) } | Sort-Object)
if ($docOnly.Count) { $fail += "文档有、码表没有：$($docOnly -join ', ')" }
if ($catOnly.Count) { $fail += "码表有、文档没有：$($catOnly -join ', ')" }

"源码报出的码 : $($srcCodes.Count)"
"码表         : $($catCodes.Count) 个码 / $($cat.entries.Count) 条文案"
"文档         : $($docCodes.Count)"
"自举侧       : $($bootCodes.Count)（$((@($bootCodes.Keys | Sort-Object)) -join ' ')）"

# —— 自举侧覆盖率（C 项）——
# 自举侧是一个 C 转译器：它没有执行期，也没有 AST 入口和 LSP 服务，所以下面三类码
# 结构上不可能从 bootstrap\imporc.impor 里报出来。除此之外的每一个码，自举侧都必须有
# 发射点——否则同一份源在两个后端上，一个能给码、一个只能给一句裸文案。
$nativeOnly = @{
    # 运行期（imp.exe 执行、VM 才会遇到；转译器不执行程序）
    'E1001' = '运行期 ZeroDivision'
    'E1003' = '运行期 IndexError'
    'E1004' = '运行期 KeyError'
    'E1005' = '运行期 ValueError'
    'E1006' = '运行期 AttributeError'
    'E1007' = '运行期 AssertionError'
    'E1011' = '运行期 RecursionError'
    'E1012' = '运行期 OverflowError'
    'E1020' = '运行期 StepLimit（生成产物里的计数闸门，不是编译器报的）'
    'E1021' = '运行期 TimeLimit'
    'E1022' = '运行期 MemoryLimit'
    'E1023' = '运行期 OutputLimit'
    'E1024' = '运行期 AllocLimit'
    'E1099' = '运行期未分类'
    # 编译期，但只在原生侧有：自举侧是 C 程序，没有显式分配器，也拿不到 malloc 失败
    'E1013' = '编译期 MemoryError（原生侧 malloc 失败；自举侧没有分配器可查）'
}
$otherLayerCodes = @{ 'E2103' = 'python 层'; 'E3101' = 'lsp 层' }
foreach ($e in $cat.entries) {
    if ($e.layer -eq 'ast') { $otherLayerCodes[$e.code] = 'ast 层（JSON AST 入口）' }
}
$catalogOnly = @{ 'E2008' = '码表里有、两套后端都没有发射点（冒号继承已被 E2002 挡下）' }

$bootExpected = @($catCodes.Keys | Where-Object {
    -not $nativeOnly.ContainsKey($_) -and -not $otherLayerCodes.ContainsKey($_) -and -not $catalogOnly.ContainsKey($_)
} | Sort-Object)
$missingInBoot = @($bootExpected | Where-Object { -not $bootCodes.ContainsKey($_) })
"自举侧应持   : $($bootExpected.Count) 个码（码表 $($catCodes.Count) − 运行期 $($nativeOnly.Count) − ast/其他层 $($otherLayerCodes.Count) − 码表独占 $($catalogOnly.Count)）"
if ($missingInBoot.Count) {
    $fail += "自举侧缺码（编译期该有却没有发射点）：$($missingInBoot -join ' ')"
}
$bootExtra = @($bootCodes.Keys | Where-Object { -not $catCodes.ContainsKey($_) } | Sort-Object)
if ($bootExtra.Count) { $fail += "自举侧报了码表里没有的码：$($bootExtra -join ' ')" }

if ($fail.Count) {
    ""
    foreach ($f in $fail) { "失败：$f" }
    exit 1
}
""
"四方对账通过（源码 $($srcCodes.Count) = 码表 $($catCodes.Count) = 文档 $($docCodes.Count)；自举侧 $($bootCodes.Count) / 应持 $($bootExpected.Count)）"
