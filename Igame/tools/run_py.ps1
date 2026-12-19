# 跑编译版游戏（先 tools\build_py.ps1 产出）。
# 用法：pwsh -File tools\run_py.ps1 civ
param([Parameter(Mandatory = $true)][string]$name)

$root = Split-Path -Parent $PSScriptRoot
$pyexe = 'D:\编程软件\python3.11\python.exe'
$entry = Join-Path $root ('build\py\' + $name + '_game.py')
if (-not (Test-Path $entry)) {
    $alt = Get-ChildItem (Join-Path $root 'build\py') -Filter ($name + '_*.py') -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($null -eq $alt) { Write-Output ("没有编译版：" + $name + "，先跑 tools\build_py.ps1"); exit 1 }
    $entry = $alt.FullName
}
# IMPOR_COMPILED=1：被 import 的 .impor 库（igfx / imath / igames）也在导入时转译，
# 否则只有游戏脚本本身是编译态，库里的热函数仍然是解释执行。
$env:IMPOR_COMPILED = '1'
Push-Location $root
try {
    & $pyexe -X utf8 $entry
} finally {
    Pop-Location
}