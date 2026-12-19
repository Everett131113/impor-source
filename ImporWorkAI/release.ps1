# Impor 发布流程：先跑回归，全绿才打包
#   pwsh -File release.ps1                跑测试 + 打包 zip（含 .sha256）
#   pwsh -File release.ps1 -SkipPackage   只跑回归，不打包
#   pwsh -File release.ps1 -SkipLang      跳过语言侧专项用例（只跑 lib 三套件）
#   pwsh -File release.ps1 -DryRun        只打印将要做什么，不执行
# 任一测试套件失败时立即中止，不会产出新的发布包。

param(
    [switch]$SkipTests,
    [switch]$SkipPackage,
    [switch]$SkipLang,
    [switch]$DryRun,
    [string]$Python = ""
)

$ErrorActionPreference = "Stop"
$OutputEncoding = [System.Text.Encoding]::UTF8
$env:PYTHONIOENCODING = "utf-8"
$root = $PSScriptRoot

# ---- 1. 找解释器目录（Impor <x.y.z>）----
$dirs = Get-ChildItem -LiteralPath $root -Directory | Where-Object { $_.Name -match '^Impor \d+\.\d+(\.\d+)?$' }
if (-not $dirs) {
    Write-Host "项目根目录下找不到 Impor <版本> 安装目录" -ForegroundColor Red
    exit 1
}
$interp = $dirs | Sort-Object { [version](($_.Name -replace '^Impor ', '') + $(if ($_.Name -match '^\S+ \d+\.\d+$') { '.0' } else { '' })) } -Descending | Select-Object -First 1
$ver = $interp.Name -replace '^Impor ', ''
# VERSION 文件是版本号真源（目录名允许沿用历史），包名与日志都以它为准
$verFile0 = Join-Path $interp.FullName "VERSION"
if (Test-Path -LiteralPath $verFile0) {
    $v0 = (Get-Content -LiteralPath $verFile0 -Raw).Trim()
    if ($v0) { $ver = $v0 }
}
$pkgName = "Impor-$ver-Windows-x64.zip"
$distDir = Join-Path $root "dist"
$zipPath = Join-Path $distDir $pkgName

Write-Host "项目根  ：$root"
Write-Host "解释器  ：$($interp.FullName)"
Write-Host "版本号  ：$ver（来自 VERSION；目录名 $($interp.Name)）"
$updateJson = Join-Path $root "update.json"
if (Test-Path -LiteralPath $updateJson) {
    try {
        $uj = Get-Content -LiteralPath $updateJson -Raw | ConvertFrom-Json
        Write-Host "update.json：$($uj.version)（channel $($uj.channel)）"
    } catch { }
}

if ($DryRun) {
    Write-Host ""
    Write-Host "[DryRun] 将依次执行：" -ForegroundColor Cyan
    Write-Host "  1) pwsh -File lib\run_tests.ps1 -ImporDir `"$($interp.FullName)`""
    Write-Host "  2) python -m unittest tests.test_v5173_fixes（语言侧专项用例，-SkipLang 可跳过）"
    Write-Host "  3) 复制 $($interp.Name) 到临时目录（跳过 __pycache__ / .impor-cache）"
    Write-Host "  4) 打包到 $zipPath"
    Write-Host "  5) 生成 $pkgName.sha256"
    exit 0
}

# ---- 2. 回归门禁 ----
if (-not $SkipTests) {
    Write-Host ""
    Write-Host "── 回归门禁：三个测试套件 ──" -ForegroundColor Cyan
    $targs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $root "lib\run_tests.ps1"), "-ImporDir", $interp.FullName)
    if ($Python) { $targs += @("-Python", $Python) }
    & pwsh @targs
    if ($LASTEXITCODE -ne 0) {
        Write-Host ""
        Write-Host "回归未通过，发布中止（未生成任何发布包）" -ForegroundColor Red
        exit 1
    }
}

if ($SkipPackage) {
    Write-Host ""
    Write-Host "已跳过打包（-SkipPackage）" -ForegroundColor Yellow
    exit 0
}

# ---- 2.5 语言侧回归（改了解释器本体就跑；默认必跑）----
if (-not $SkipTests -and -not $SkipLang) {
    Write-Host ""
    Write-Host "── 语言侧回归：本轮修复的专项用例 ──" -ForegroundColor Cyan
    $py = if ($Python) { $Python } else { "python" }
    Push-Location $interp.FullName
    try {
        & $py -X utf8 -m unittest tests.test_v5173_fixes -q
        $langRc = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    if ($langRc -ne 0) {
        Write-Host ""
        Write-Host "语言侧回归未通过，发布中止（未生成任何发布包）" -ForegroundColor Red
        exit 1
    }
}

# ---- 3. 打包 ----
Write-Host ""
Write-Host "── 打包 ──" -ForegroundColor Cyan
& pwsh -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root "package.ps1") -InterpDir $interp.FullName -OutDir $distDir
exit $LASTEXITCODE