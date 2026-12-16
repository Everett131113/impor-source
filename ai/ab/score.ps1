param(
    [string]$Inbox = "",
    [switch]$Eval
)

# 三个模型只读规格写 Impor 的盲测判分器。
# 输入：ai/ab/inbox/ 下每个模型交上来的脚本，文件名 <模型名>_<题号>.impor，例如 gpt_AB1.impor
# 判分：只跑被测脚本，逐行比对 ai/ab/expected/<题号>.txt，逐字节相同才算过
# 用法：
#   .\score.ps1              用 C 后端（验收口径）
#   .\score.ps1 -Eval        用纯解释器（辅助定位：是语言的锅还是模型的锅）

$ErrorActionPreference = "Stop"
# 被测脚本会输出中文：不设 UTF-8，管道会把中文按 ANSI 解码成乱码，导致「输出不一致」的假失败
$OutputEncoding = New-Object System.Text.UTF8Encoding($false)
[Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = Split-Path -Parent (Split-Path -Parent $here)
if ([string]::IsNullOrWhiteSpace($Inbox)) { $Inbox = Join-Path $here "inbox" }
$expDir = Join-Path $here "expected"

$native = Join-Path $proj "impor_native.exe"
$evalExe = Join-Path $proj "tools\impor_eval.exe"
$backendName = if ($Eval) { "eval" } else { "native" }

function Normalize([string]$s) {
    if ($null -eq $s) { return "" }
    $s = $s -replace "`r`n", "`n"
    return $s.TrimEnd("`n")
}

$files = Get-ChildItem -LiteralPath $Inbox -Filter *.impor -ErrorAction SilentlyContinue | Sort-Object Name
if (-not $files) {
    Write-Output ("inbox 里没有 .impor：" + $Inbox)
    Write-Output "命名规则：<模型名>_<题号>.impor，题号取 AB1..AB5"
    exit 0
}

$rows = @()
foreach ($f in $files) {
    $base = [IO.Path]::GetFileNameWithoutExtension($f.Name)
    $m = [regex]::Match($base, '^(?<model>.+?)_(?<task>AB\d+)(?<ver>_v\d+)?$')
    if (-not $m.Success) {
        $rows += [pscustomobject]@{ File = $f.Name; Model = "?"; Task = "?"; Result = "SKIP"; Detail = "文件名不合规则" }
        continue
    }
    $model = $m.Groups['model'].Value
    $ver = $m.Groups['ver'].Value
    if ($ver) { $model = $model + $ver }
    $task = $m.Groups['task'].Value
    $expPath = Join-Path $expDir ($task + ".txt")
    if (-not (Test-Path -LiteralPath $expPath)) {
        $rows += [pscustomobject]@{ File = $f.Name; Model = $model; Task = $task; Result = "SKIP"; Detail = "缺期望输出" }
        continue
    }

    Push-Location $proj
    try {
        if ($Eval) {
            $out = (& $evalExe $f.FullName 2>&1 | Out-String)
        } else {
            $raw = (& $native run $f.FullName 2>&1 | Out-String)
            $out = (($raw -split "`r?`n") | Where-Object { $_ -notmatch '已生成' }) -join "`n"
        }
        $code = $LASTEXITCODE
    } finally {
        Pop-Location
    }

    $want = Normalize ([IO.File]::ReadAllText($expPath))
    $got = Normalize $out
    if ($code -ne 0) {
        $rows += [pscustomobject]@{ File = $f.Name; Model = $model; Task = $task; Result = "FAIL"; Detail = "退出码 $code" }
    } elseif ($got -ceq $want) {
        $rows += [pscustomobject]@{ File = $f.Name; Model = $model; Task = $task; Result = "PASS"; Detail = "" }
    } else {
        $rows += [pscustomobject]@{ File = $f.Name; Model = $model; Task = $task; Result = "FAIL"; Detail = "输出不一致" }
    }
}

$rows | Format-Table -AutoSize

$pass = ($rows | Where-Object { $_.Result -eq "PASS" }).Count
$fail = ($rows | Where-Object { $_.Result -eq "FAIL" }).Count
$skip = ($rows | Where-Object { $_.Result -eq "SKIP" }).Count
Write-Output ""
Write-Output ("后端: " + $backendName + "   通过 " + $pass + "   失败 " + $fail + "   跳过 " + $skip)
Write-Output ""
Write-Output "按模型汇总（一次通过率）："
$rows | Where-Object { $_.Model -ne "?" } | Group-Object Model | ForEach-Object {
    $p = ($_.Group | Where-Object { $_.Result -eq "PASS" }).Count
    $t = $_.Count
    Write-Output ("  " + $_.Name + "  " + $p + "/" + $t)
}