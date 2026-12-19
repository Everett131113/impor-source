# ImporOS 1.6 一键构建 + 自检
#
# 用法： pwsh -File build.ps1            （构建 -O0，然后跑自检）
#        pwsh -File build.ps1 -SkipTest  （只构建）
#        pwsh -File build.ps1 -Opt -O2   （换优化级）
#
# 只需要在编译期准备：Impor 5.6.0（PYTHONPATH 指向它）、Python、gcc（MinGW64）。

param(
    [switch]$SkipTest,
    [string]$Opt = "-O0",
    [string]$ImporHome = "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.6.0",
    [string]$GccBin = "C:\Program Files (x86)\Dev-Cpp\MinGW64\bin",
    [string]$Python = "D:\编程软件\python3.11\python.exe"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src = Join-Path $root "src"
$exe = Join-Path $root "ImporOS.exe"

if (-not (Test-Path -LiteralPath $ImporHome)) { throw "找不到 Impor 工具链：$ImporHome（用 -ImporHome 指定）" }
if (-not (Test-Path -LiteralPath $Python)) {
    $Python = (Get-Command python -ErrorAction SilentlyContinue).Source
    if (-not $Python) { throw "找不到 python（用 -Python 指定）" }
}
if (Test-Path -LiteralPath $GccBin) {
    $env:Path = $GccBin + ";" + $env:Path
} else {
    Write-Warning "gcc 目录不存在：$GccBin（若 PATH 里已有 gcc 可忽略）"
}
$env:PYTHONPATH = $ImporHome

Push-Location $src
try {
    Write-Host "==> 构建 $exe  ($Opt)"
    & $Python -m impor build kernel.impor -o $exe --cc gcc $Opt
    if ($LASTEXITCODE -ne 0) { throw "构建失败，退出码 $LASTEXITCODE" }

    $size = (Get-Item -LiteralPath $exe).Length
    Write-Host ("==> 产物 {0:N0} 字节（{1:N2} MB）" -f $size, ($size / 1MB))
} finally {
    Pop-Location
}

if ($SkipTest) {
    Write-Host "==> 已跳过自检（-SkipTest）"
    exit 0
}

Write-Host "==> 自检（243 项）"
& $exe --selftest
$code = $LASTEXITCODE
if ($code -eq 0) {
    Write-Host "==> 自检全过"
} else {
    Write-Host "==> 自检有失败项，退出码 $code"
}
exit $code
