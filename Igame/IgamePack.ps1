# ============================================================
# Igame 一键打包（PowerShell 版，由 打包游戏.bat 调用）
# ------------------------------------------------------------
# 用法：
#   .\IgamePack.ps1                # 交互选择
#   .\IgamePack.ps1 lastdef        # 指定 id
#   .\IgamePack.ps1 --all          # 全部
#   .\IgamePack.ps1 games\x\y.impor
# 产物：dist\<id>.exe（imporc 原生）；编译失败时回落 dist\<id>.run.bat
# ============================================================

param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Args0)

$ErrorActionPreference = 'Continue'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location -LiteralPath $Root

$Impor = 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'
$Py = 'D:\编程软件\python3.11\python.exe'
$Imporc = Join-Path $Impor 'impor\imporc.exe'

if (-not (Test-Path -LiteralPath $Imporc)) {
    Write-Host "[错误] 找不到 $Imporc" -ForegroundColor Red
    Write-Host "       请修改 IgamePack.ps1 里的 `$Impor 变量"
    exit 1
}
$Dist = Join-Path $Root 'dist'
if (-not (Test-Path -LiteralPath $Dist)) { New-Item -ItemType Directory -Path $Dist | Out-Null }

$Games = @('menu', 'night', 'lex2048', 'lexrain', 'rush', 'lastdef', 'lifetree', 'lifeline', 'biocomp', 'netduel', 'coopdef', 'rogue',
    'xiangqi', 'lexmelon', 'dawn', 'radio', 'lasttrain', 'twentyfive', 'lms3d', 'longmarch', 'jademaster', 'civ',
    'moba', 'ring', 'delta', 'blackout', 'lastwater', 'rainwalk', 'lamp', 'demolish', 'codecity', 'tianwen')

function Build-One([string]$ScriptPath) {
    $abs = (Resolve-Path -LiteralPath $ScriptPath).Path
    $gid = Split-Path -Parent $abs | Split-Path -Leaf
    $out = Join-Path $Dist ($gid + '.exe')
    $run = Join-Path $Dist ($gid + '.run.bat')
    Write-Host ""
    Write-Host "=== 打包 $gid ==="
    Write-Host "    脚本 $abs"
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
    & $Imporc build $abs -o $out 2>&1 | ForEach-Object { Write-Host "    $_" }
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $out)) {
        Write-Host "  [回落] 原生编译没通过（imporc 的 FFI / 标准模块支持不全），改出解释器启动脚本" -ForegroundColor Yellow
        $lines = @(
            '@echo off',
            'chcp 65001 >nul',
            "cd /d `"$Root`"",
            "`"$Py`" -X utf8 `"$Root\launch_game.py`" `"$abs`"",
            'if errorlevel 2 pause',
            'exit /b 0'
        )
        Set-Content -LiteralPath $run -Value ($lines -join "`r`n") -Encoding utf8
        Write-Host "  已生成 $run"
    }
    else {
        Write-Host "  [完成] $out  ($([math]::Round((Get-Item -LiteralPath $out).Length/1024)) KB)" -ForegroundColor Green
    }
}

function Resolve-Script([string]$key) {
    if ($key -match '\.impor$') {
        if (Test-Path -LiteralPath $key) { return (Resolve-Path -LiteralPath $key).Path }
        return $null
    }
    $p1 = Join-Path $Root "games\$key\game.impor"
    $p2 = Join-Path $Root "games\$key\native.impor"
    $p3 = Join-Path $Root "games\$key\$key.impor"
    if (Test-Path -LiteralPath $p1) { return $p1 }
    if (Test-Path -LiteralPath $p2) { return $p2 }
    if (Test-Path -LiteralPath $p3) { return $p3 }
    return $null
}

$arg = if ($Args0.Count -gt 0) { $Args0[0] } else { '' }

if (-not $Imporc) { exit 1 }

if ($arg -eq '--all') {
    foreach ($g in $Games) {
        $s = Resolve-Script $g
        if ($s) { Build-One $s } else { Write-Host "[跳过] $g 无脚本" -ForegroundColor DarkGray }
    }
}
elseif ($arg -eq '') {
    Write-Host "可打包的游戏："
    for ($i = 0; $i -lt $Games.Count; $i++) { Write-Host ("  {0}. {1}" -f ($i + 1), $Games[$i]) }
    $sel = Read-Host "输入编号（回车 = lastdef）"
    if ([string]::IsNullOrWhiteSpace($sel)) { $sel = 'lastdef' }
    if ($sel -match '^\d+$' -and [int]$sel -ge 1 -and [int]$sel -le $Games.Count) {
        $s = Resolve-Script $Games[[int]$sel - 1]
    }
    else {
        $s = Resolve-Script $sel
    }
    if (-not $s) { Write-Host "[错误] 找不到对应脚本" -ForegroundColor Red; exit 1 }
    Build-One $s
}
else {
    $s = Resolve-Script $arg
    if (-not $s) { Write-Host "[错误] 找不到 $arg 对应的脚本" -ForegroundColor Red; exit 1 }
    Build-One $s
}

Write-Host ""
Write-Host "产物目录：$Dist"
Get-ChildItem -LiteralPath $Dist | ForEach-Object { Write-Host ("  " + $_.Name) }
