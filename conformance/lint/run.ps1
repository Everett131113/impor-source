# conformance\lint\run.ps1 —— 5.18 lint 口径的正反用例
#
#   usage:  run.ps1              跑全部用例
#           run.ps1 -Only 03     只跑名字含 "03" 的用例
#
# 每个用例是 <name>.impor + <name>.expect：
#   .expect 写期望出现的关键词（如「混用」「省略 set」），写 n 表示两条都不许出现。
# 走的是真实用户路径 python -m impor lint --style，不是内部函数，改动一旦走偏就会被抓到。

param([string]$Only = '')

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $here)   # conformance\lint -> 项目根
$python = 'python'

$cases = Get-ChildItem -LiteralPath $here -Filter '*.impor' |
    Where-Object { -not $Only -or $_.Name -match [regex]::Escape($Only) } |
    Sort-Object Name
if (-not $cases) { Write-Host "没有匹配的用例"; exit 2 }

$pass = 0; $fail = 0
Push-Location $root
try {
    foreach ($case in $cases) {
        $expectFile = [IO.Path]::ChangeExtension($case.FullName, '.expect')
        $expect = if (Test-Path -LiteralPath $expectFile) {
            (Get-Content -LiteralPath $expectFile -Raw).Trim()
        } else { 'n' }
        $out = (& $python -m impor lint --style $case.FullName 2>&1 | Out-String)
        $undefined = ($LASTEXITCODE -ne 0)

        $ok = $true
        $why = ''
        if ($expect -eq 'n') {
            foreach ($kw in @('混用', '省略 set')) {
                if ($out -match [regex]::Escape($kw)) { $ok = $false; $why = "不该报「$kw」却报了" }
            }
        } else {
            foreach ($kw in ($expect -split "`r?`n" | Where-Object { $_.Trim() })) {
                if ($out -notmatch [regex]::Escape($kw.Trim())) { $ok = $false; $why = "没报「$kw」" }
            }
        }
        if ($undefined -and $ok) { $ok = $false; $why = 'lint 退出码非 0（解析失败？）' }

        if ($ok) { $pass++; Write-Host ("  PASS  " + $case.Name) }
        else { $fail++; Write-Host ("  FAIL  " + $case.Name + " —— " + $why); Write-Host ($out.TrimEnd()) }
    }
} finally { Pop-Location }

Write-Host ""
Write-Host ("lint 用例: {0} 通过 / {1} 失败" -f $pass, $fail)
exit $(if ($fail) { 1 } else { 0 })
