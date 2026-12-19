# bootstrap_diag.ps1 —— 自举侧与原生侧的「报错码」对账
# ---------------------------------------------------------------------------
# 原生侧（imporc_core/build/imp.exe）的错误码来自 imp_catalog.c；
# 自举侧（impor/imporc.exe，由 bootstrap\imporc.impor 编译）原本是 70 处
# 散落的 `print(gname, ": 第", ... , "行: ...")`，一条码都没有。
#
# 这个闸门拿同一份 syntax 语料分别喂给两个编译器，只比较「码」：
#   * 自举侧报出来的码，必须在本码表里（不许造码）
#   * 自举侧报了码的地方，必须同时给出「为什么 / 修复 / 文档」三段
#   * 与原生侧同一用例的码一致率（仅统计两边都报码的用例）
#
# 用法：
#   pwsh -File tools\bootstrap_diag.ps1                    # 当前种子
#   pwsh -File tools\bootstrap_diag.ps1 -Exe impor\旧.exe   # 指定某个二进制（做前后对比）
#   pwsh -File tools\bootstrap_diag.ps1 -Verbose            # 逐条打印
#
# 退出码：0 通过；2 自举侧出现了码表里没有的码；3 报了码却没有六段式

param(
    [string]$Exe = "",
    [switch]$Detail
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if ($Exe -eq "") { $Exe = Join-Path $root "impor\imporc.exe" }
elseif (-not [IO.Path]::IsPathRooted($Exe)) { $Exe = Join-Path $root $Exe }
if (-not (Test-Path $Exe)) { Write-Host "找不到编译器：$Exe"; exit 1 }

$native = Join-Path $root "imporc_core\build\imp.exe"
$corpus = Join-Path $root "conformance\diag\syntax.json"
$cases = [IO.File]::ReadAllText($corpus) | ConvertFrom-Json
$known = @{}
foreach ($c in $cases) { if ($c.expect.code) { $known[$c.expect.code] = 1 } }
# 码表里的全集（含运行期码），自举侧报的码必须落在这里
$catalog = @{}
& $native --dump-catalog | Out-String | ConvertFrom-Json | ForEach-Object { $_.entries } |
    ForEach-Object { $catalog[$_.code] = 1 }
$known = $catalog

$tmp = Join-Path $env:TEMP ("bdiag-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Force $tmp | Out-Null

$withCode = 0; $six = 0; $same = 0; $both = 0; $bogus = @(); $half = @()
foreach ($c in $cases) {
    $f = Join-Path $tmp ($c.name + ".impor")
    [IO.File]::WriteAllText($f, $c.src, [Text.UTF8Encoding]::new($false))
    $out = (& $Exe $f 2>&1 | Out-String)
    $codes = [regex]::Matches($out, "\[(E\d{4})\]") | ForEach-Object { $_.Groups[1].Value }
    $uniq = @($codes | Select-Object -Unique)
    if ($uniq.Count -gt 0) {
        $withCode++
        $n = 0
        if ($out -match "为什么：") { $n++ }
        if ($out -match "修复：") { $n++ }
        if ($out -match "文档： docs/errors.md#") { $n++ }
        if ($n -ge 3) { $six++ } elseif ($half.Count -lt 8) { $half += $c.name }
        foreach ($k in $uniq) { if (-not $catalog.ContainsKey($k)) { $bogus += "$($c.name):$k" } }
        $exp = $c.expect.code
        if ($exp) {
            $both++
            if ($uniq -contains $exp) { $same++ }
        }
    }
    if ($Detail) { Write-Host ("{0,-26} {1}" -f $c.name, ($uniq -join ",")) }
}

Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue

Write-Host "用例总数              $($cases.Count)"
Write-Host "自举侧报出码的用例    $withCode"
Write-Host "其中六段式齐全        $six"
Write-Host "与原生侧码一致        $same / $both（两边都报码的用例）"
if ($half.Count -gt 0) { Write-Host "缺六段式的用例        $($half -join ', ')" }
if ($bogus.Count -gt 0) { Write-Host "码表里没有的码        $($bogus -join ', ')" }

if ($bogus.Count -gt 0) { Write-Host "失败：自举侧出现了码表之外的码"; exit 2 }
if ($six -ne $withCode) { Write-Host "失败：报了码但没给完整解释"; exit 3 }
Write-Host "通过"
exit 0
