# Impor AI 评测：跑参考解，逐行比对期望输出
# 用法：
#   .\run.ps1              # 默认用 C 后端（impor_native.exe run）
#   .\run.ps1 -Backend eval # 用纯解释器（tools\impor_eval.exe）
param([ValidateSet("native", "eval")][string]$Backend = "native")

$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$ai = Split-Path -Parent $here
$proj = Split-Path -Parent $ai

$native = Join-Path $proj "impor_native.exe"
$eval = Join-Path $proj "tools\impor_eval.exe"
$solutions = Join-Path $here "solutions"
$expected = Join-Path $here "expected"

function Normalize([string[]]$lines) {
    if ($null -eq $lines) { return "" }
    $text = ($lines -join "`n")
    $text = $text -replace "`r`n", "`n"
    return $text.TrimEnd("`n")
}

$pass = 0
$fail = 0
$rows = @()

Get-ChildItem $solutions -Filter *.impor | Sort-Object Name | ForEach-Object {
    $name = $_.BaseName
    $expFile = Join-Path $expected ($name + ".txt")
    if (-not (Test-Path $expFile)) {
        $rows += [pscustomobject]@{ Name = $name; Result = "SKIP"; Detail = "缺期望文件" }
        return
    }

    $argv = @()
    if ($Backend -eq "native") { $argv = @($native, "run", $_.FullName) }
    else { $argv = @($eval, $_.FullName) }

    $actualLines = & $argv[0] $argv[1] $argv[2] 2>$null
    $code = $LASTEXITCODE
    # native 后端会往 stdout 打一行「已生成 ...exe」，不是程序输出
    $actualLines = @($actualLines | Where-Object { $_ -notmatch '已生成' })
    $actual = Normalize $actualLines
    $want = Normalize (Get-Content $expFile -Encoding utf8)

    if ($code -ne 0) {
        $fail++
        $rows += [pscustomobject]@{ Name = $name; Result = "FAIL"; Detail = "退出码 $code" }
    }
    elseif ($actual -ceq $want) {
        $pass++
        $rows += [pscustomobject]@{ Name = $name; Result = "PASS"; Detail = "" }
    }
    else {
        $fail++
        $rows += [pscustomobject]@{ Name = $name; Result = "FAIL"; Detail = "输出不一致" }
        Write-Host ""
        Write-Host "----- $name 期望 -----" -ForegroundColor Yellow
        Write-Host $want
        Write-Host "----- $name 实际 -----" -ForegroundColor Yellow
        Write-Host $actual
    }
}

Write-Host ""
$rows | Format-Table -AutoSize | Out-String -Width 120 | Write-Host
Write-Host ("后端: {0}   通过 {1}   失败 {2}   通过率 {3:P0}" -f $Backend, $pass, $fail, ($pass / [math]::Max(1, $pass + $fail)))
if ($fail -gt 0) { exit 1 }