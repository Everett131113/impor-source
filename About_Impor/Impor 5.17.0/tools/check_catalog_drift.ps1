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
    Select-String -LiteralPath $bootPath -Pattern 'E\d{4}' -AllMatches |
        ForEach-Object { $_.Matches.Value } | ForEach-Object { $bootCodes[$_] = $true }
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
"自举侧       : $($bootCodes.Count)（仅报告：$((@($bootCodes.Keys | Sort-Object)) -join ' ')）"
$missingInBoot = @($catCodes.Keys | Where-Object { -not $bootCodes.ContainsKey($_) } | Sort-Object)
if ($missingInBoot.Count) { "自举侧缺 $($missingInBoot.Count) 个码：$($missingInBoot -join ' ')" }

if ($fail.Count) {
    ""
    foreach ($f in $fail) { "失败：$f" }
    exit 1
}
""
"四方对账通过（源码 $($srcCodes.Count) = 码表 $($catCodes.Count) = 文档 $($docCodes.Count)）"
