# 错误码总表：从源码里挖出系统真正会报的每一个 E 码，逐个跑 `impor explain`，
# 任何一个解释不出来就判失败（退出码 1）。同时重建 docs\错误码总表.md。
# 用法：pwsh -File tools\check_error_codes.ps1   （在发行树根目录）

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$src = @(
    'impor\c_runtime.c',
    'launcher\impor_cli.impor',
    'impor\errors.py',
    'impor\diagnostics.py',
    'imporc.exe.impsrc'
)

$codes = @{}
foreach ($f in $src) {
    $path = Join-Path $root $f
    if (-not (Test-Path -LiteralPath $path)) { continue }
    Select-String -LiteralPath $path -Pattern 'E1\d{3}' -AllMatches |
        ForEach-Object { $_.Matches.Value } |
        ForEach-Object { $codes[$_] = $true }
}
$list = $codes.Keys | Sort-Object

Set-Location $root
$rows = @()
$missing = @()
foreach ($c in $list) {
    $out = (& impor explain $c 2>&1) -join "`n"
    # 2026-12-19：docs\errors.md 的表格首列变成 markdown 链接（| [E1001](#E1001) | …），
    # 老的 `^\|\s*E1001\s*\|` 一律匹配不到，于是「21 个码全未覆盖」。这里两种写法都认。
    $row = ($out -split "`n" | Where-Object { $_ -match "^\|\s*(\[)?$c(\])?(\([^)]*\))?\s*\|" } | Select-Object -First 1)
    if (-not $row) {
        $missing += $c
        $rows += "| $c | （explain 未覆盖） | — | — |"
    } else {
        $rows += $row.Trim()
    }
}

$md = @()
$md += "# Impor 错误码总表（自动生成）"
$md += ""
$md += "生成时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm')　来源：impor\c_runtime.c、launcher\impor_cli.impor、impor\errors.py、impor\diagnostics.py、imporc.exe.impsrc"
$md += ""
$md += "覆盖：$($list.Count) 个码，`impor explain` 未覆盖 $($missing.Count) 个。"
$md += ""
$md += "| 码 | 异常 | 含义 | 典型触发 | "
$md += "|---|---|---|---|"
$md += $rows
$md += ""
$md += "## 怎么查"
$md += ""
$md += '```'
$md += 'impor explain E1020'
$md += '```'
$md += ""
$md += "## 预算类（E1020–E1024）在原生后端的行为"
$md += ""
$md += "- E1020 语句条数：**只在 `impor run --steps N` 时生效**（产物用 `-DRT_STEPS` 重编，每条语句计数一次）。普通产物不计步，因为那条「每句读一次上限再分支」在紧循环上要付一倍的时间。"
$md += "- E1021 墙钟：看门狗线程，任何产物都生效，`--ms N` 或产物自身命令行 `--max-ms N`。"
$md += "- E1022 / E1023 / E1024：内存、输出量、单次分配，任何产物都生效。"
$md += "- 退出码统一是 1（与解释器一致）；要区分是哪一类，看 stderr 里的 `[E10xx]`。"

Set-Content -LiteralPath (Join-Path $root 'docs\错误码总表.md') -Value $md -Encoding UTF8

"码数=$($list.Count)  未覆盖=$($missing.Count)"
if ($missing.Count -gt 0) {
    "未覆盖：" + ($missing -join ', ')
    exit 1
}
"docs\错误码总表.md 已重建"
