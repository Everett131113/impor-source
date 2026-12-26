# tools\conformance_baseline.ps1 —— conformance 基线闸门（5.18.0 Beta 门槛 G8）
#
#   跑 conformance\check.bat，把"通过率"和"失败清单"跟 conformance\baseline.json 对账：
#     · 出现基线里没有的失败        → 失败（新坑不许悄悄进来）
#     · 基线里登记过的用例现在通过了 → 也算失败（已收口就得销账，否则账本会烂）
#
#   usage:  conformance_baseline.ps1            对账，退出码 0/1
#           conformance_baseline.ps1 -Update    用本次读数重写基线（销账/记账用）
#           conformance_baseline.ps1 -Only 131   只跑部分用例（调试用，不参与对账）
#
#   口径：不走 Python，纯粹 impor\imporc.exe 编译 + 跑产物 + 比 golden。

param(
    [switch]$Update,
    [string]$Only = ''
)

$ErrorActionPreference = 'Continue'
$OutputEncoding = [System.Text.Encoding]::UTF8
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path -Parent $PSScriptRoot
$baselinePath = Join-Path $root 'conformance\baseline.json'
$log = Join-Path $env:TEMP ("impor_conf_" + [guid]::NewGuid().ToString('N').Substring(0, 6) + ".log")

Write-Host "跑 conformance（约 6 分钟，184 项）..." -ForegroundColor Cyan
Push-Location $root
try {
    if ($Only) { & cmd /c "conformance\check.bat -Only $Only" 2>&1 | Tee-Object -FilePath $log | Out-Null }
    else { & cmd /c "conformance\check.bat" 2>&1 | Tee-Object -FilePath $log | Out-Null }
} finally { Pop-Location }

$text = Get-Content -LiteralPath $log -Raw
$m = [regex]::Match($text, 'pass\s+(\d+)\s*/\s*(\d+)')
if (-not $m.Success) {
    Write-Host "读不出通过数——check.bat 没跑起来？完整输出：$log" -ForegroundColor Red
    Write-Host ($text.Trim() | Select-Object -First 1)
    exit 2
}
$pass = [int]$m.Groups[1].Value
$total = [int]$m.Groups[2].Value

# 失败清单在 "fail N" 之后，缩进四格的 "名字 : 原因"
$fails = [System.Collections.Generic.List[object]]::new()
$inFails = $false
foreach ($line in ($text -split "`r?`n")) {
    if ($line -match '^\s*fail\s+\d+') { $inFails = $true; continue }
    if ($inFails) {
        if ($line -match '^\s{2,}(\S+)\s*:\s*(.+)$') {
            $fails.Add([pscustomobject]@{ case = $Matches[1]; reason = $Matches[2].Trim() })
        } elseif ($line.Trim()) { $inFails = $false }
    }
}

Write-Host ""
Write-Host ("本次读数：{0} / {1} 通过，{2} 项失败" -f $pass, $total, $fails.Count)
foreach ($f in $fails) { Write-Host ("   FAIL  {0}  —— {1}" -f $f.case, $f.reason) }

if ($Only) {
    Write-Host "(-Only 只跑了一部分用例，不参与对账)" -ForegroundColor DarkGray
    exit 0
}

if (-not (Test-Path -LiteralPath $baselinePath)) {
    if (-not $Update) {
        Write-Host "没有基线文件 conformance\baseline.json（用 -Update 建一份）" -ForegroundColor Yellow
        exit 1
    }
}

if ($Update) {
    $ver = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
    $old = if (Test-Path -LiteralPath $baselinePath) { Get-Content -LiteralPath $baselinePath -Raw | ConvertFrom-Json } else { $null }
    $entries = @()
    foreach ($f in $fails) {
        $prev = if ($old) { $old.known_fail | Where-Object { $_.case -eq $f.case } | Select-Object -First 1 } else { $null }
        $entries += [pscustomobject]@{
            case   = $f.case
            ledger = if ($prev) { $prev.ledger } else { 'CONF-?' }
            due    = if ($prev) { $prev.due } else { '5.19' }
            reason = $f.reason
        }
    }
    $obj = [pscustomobject]@{
        version    = $ver
        date       = (Get-Date -Format 'yyyy-MM-dd')
        total      = $total
        pass       = $pass
        note       = 'conformance 的开口账。新增失败必须在这里登记（带账目号与到期版本），已修好却没销账也算失败——不然这份基线可以靠改数字混过去。'
        known_fail = $entries
    }
    $obj | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $baselinePath -Encoding utf8
    Write-Host ("已写入基线：pass {0}/{1}，登记 {2} 项" -f $pass, $total, $entries.Count) -ForegroundColor Green
    exit 0
}

$base = Get-Content -LiteralPath $baselinePath -Raw | ConvertFrom-Json
$known = @($base.known_fail | ForEach-Object { $_.case })
$newFail = @($fails | Where-Object { $known -notcontains $_.case })
$fixed = @($known | Where-Object { ($fails | ForEach-Object { $_.case }) -notcontains $_ })

Write-Host ""
Write-Host ("基线：pass {0}/{1}，登记 {2} 项（{3}）" -f $base.pass, $base.total, $known.Count, $base.version)

$bad = 0
foreach ($f in $newFail) {
    $bad++
    Write-Host ("   新失败未登记：{0} —— {1}" -f $f.case, $f.reason) -ForegroundColor Red
}
foreach ($c in $fixed) {
    $bad++
    Write-Host ("   已收口未销账：{0}（现在通过了，请 -Update 销掉）" -f $c) -ForegroundColor Yellow
}

if ($bad) { Write-Host "conformance 基线不合格" -ForegroundColor Red; exit 1 }
Write-Host "conformance 基线合格（失败项全部在账）" -ForegroundColor Green
exit 0
