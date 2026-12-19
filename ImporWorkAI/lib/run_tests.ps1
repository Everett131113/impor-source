# ImporWorkAI 统一测试入口
# 用法：
#   pwsh -File run_tests.ps1                 跑全部三个套件
#   pwsh -File run_tests.ps1 -Suite core     只跑一个（core / all / ext）
#   pwsh -File run_tests.ps1 -Python "C:\Python313\python.exe"
# 退出码：0 = 全通过；1 = 有失败或某套件异常退出

param(
    [string]$Suite = "",
    [string]$File = "",
    [string]$Python = "",
    [string]$ImporDir = ""
)

$ErrorActionPreference = "Stop"
$OutputEncoding = [System.Text.Encoding]::UTF8
$env:PYTHONIOENCODING = "utf-8"

$libDir = $PSScriptRoot
if (-not $ImporDir) {
    $ImporDir = Join-Path (Split-Path $libDir -Parent) "Impor 5.17.0"
}
if (-not (Test-Path -LiteralPath $ImporDir)) {
    Write-Host "找不到解释器目录：$ImporDir" -ForegroundColor Red
    exit 1
}

$pythonExe = $Python
if (-not $pythonExe) {
    foreach ($cand in @("python", "py")) {
        $cmd = Get-Command $cand -ErrorAction SilentlyContinue
        if ($cmd) { $pythonExe = $cmd.Source; break }
    }
}
if (-not $pythonExe) {
    Write-Host "找不到 Python，请用 -Python 指定解释器路径" -ForegroundColor Red
    exit 1
}

$suites = @(
    [pscustomobject]@{ Key = "core"; File = "iwa_test_core.impor"; Title = "内核自测" },
    [pscustomobject]@{ Key = "all";  File = "iwa_test_all.impor";  Title = "全库自测" },
    [pscustomobject]@{ Key = "ext";  File = "iwa_test_ext.impor";  Title = "扩展能力自测" }
)
if ($File) {
    $suites = @([pscustomobject]@{ Key = "custom"; File = $File; Title = $File })
}
elseif ($Suite) {
    $suites = @($suites | Where-Object { $_.Key -eq $Suite })
    if ($suites.Count -eq 0) {
        Write-Host "没有叫 $Suite 的套件（可选 core / all / ext）" -ForegroundColor Red
        exit 1
    }
}

Write-Host "解释器：$ImporDir"
Write-Host ("套件  ：" + (($suites | ForEach-Object { $_.Key }) -join ", "))
Write-Host ""

$results = @()
$failed = 0

Push-Location -LiteralPath $ImporDir
try {
    foreach ($s in $suites) {
        $rel = "..\lib\" + $s.File
        Write-Host ("── " + $s.Title + "（" + $s.File + "）") -ForegroundColor Cyan
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $out = & $pythonExe -m impor run $rel 2>&1
        $code = $LASTEXITCODE
        $sw.Stop()

        $lines = @($out | ForEach-Object { "$_" })
        $pass = @($lines | Where-Object { $_ -match "\[PASS\]" }).Count
        $fail = @($lines | Where-Object { $_ -match "\[FAIL\]" }).Count
        $total = $null
        $verdict = ""
        foreach ($ln in $lines) {
            if ($ln -match "共\s*(\d+)\s*项") { $total = [int]$Matches[1] }
            if ($ln -match "全部通过") { $verdict = "全部通过" }
        }

        $ok = ($code -eq 0) -and ($fail -eq 0) -and ($verdict -ne "")
        if (-not $ok) { $failed++ }

        if (-not $ok -or $pass -eq 0) {
            $lines | Select-Object -Last 12 | ForEach-Object { Write-Host ("    " + $_) -ForegroundColor DarkYellow }
        }

        $results += [pscustomobject]@{
            Key     = $s.Key
            Title   = $s.Title
            Pass    = $pass
            Fail    = $fail
            Total   = if ($total) { $total } else { $pass }
            Seconds = [math]::Round($sw.Elapsed.TotalSeconds, 1)
            Verdict = if ($ok) { "PASS" } else { "FAIL" }
        }
        $color = if ($ok) { "Green" } else { "Red" }
        Write-Host ("   " + $results[-1].Verdict + "  [PASS] " + $pass + "  [FAIL] " + $fail + "  共 " + $results[-1].Total + " 项  " + $results[-1].Seconds + "s") -ForegroundColor $color
        Write-Host ""
    }
}
finally {
    Pop-Location
}

Write-Host "──────── 汇总 ────────" -ForegroundColor Cyan
$results | Format-Table Key, Title, Pass, Fail, Total, Seconds, Verdict -AutoSize | Out-String -Width 120 | Write-Host

if ($failed -gt 0) {
    Write-Host ("回归失败：" + $failed + " 个套件未通过") -ForegroundColor Red
    exit 1
}
Write-Host "回归通过：全部套件零失败" -ForegroundColor Green
exit 0