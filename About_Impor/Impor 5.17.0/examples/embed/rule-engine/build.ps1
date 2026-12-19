# build.ps1 —— 编出 rule_engine_demo.exe
#
# 依赖：
#   imporc_core\build\impcore.a              核心静态库（先跑 imporc_core\build.ps1）
#   imporc_core\build\obj\imp_embed_inproc.o 进程内嵌入层（同一个 build.ps1 产出）
#   impor\tcc\win32\tcc.exe                  随包的 tcc，32 位
#
# 这两个产物不在 impcore.a 里：imp_embed_inproc.o 是独立目标文件，
# 链接时显式带上，否则全是 undefined symbol impor_inproc_*。

param(
    [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
)

$ErrorActionPreference = "Stop"

$tcc   = Join-Path $RepoRoot "impor\tcc\win32\tcc.exe"
$embed = Join-Path $RepoRoot "imporc_core\build\obj\imp_embed_inproc.o"
$core  = Join-Path $RepoRoot "imporc_core\build\impcore.a"
$src   = Join-Path $PSScriptRoot "host_monitor.c"
$out   = Join-Path $PSScriptRoot "rule_engine_demo.exe"

foreach ($f in @($tcc, $embed, $core, $src)) {
    if (-not (Test-Path -LiteralPath $f)) {
        throw "缺少 $f —— 先跑 imporc_core\build.ps1 把核心库和嵌入层编出来"
    }
}

& $tcc `
    "-I$(Join-Path $RepoRoot 'imporc_core\src\embed')" `
    "-I$(Join-Path $RepoRoot 'imporc_core\src\core')" `
    "-I$(Join-Path $RepoRoot 'imporc_core\src\ucd')" `
    -o $out $src $embed $core

if (-not (Test-Path -LiteralPath $out)) { throw "链接没有产出 $out" }

$size = (Get-Item -LiteralPath $out).Length
Write-Output ("built: {0}  ({1:N0} 字节)" -f $out, $size)

# 跑一遍，用真实输出当验收（不看"编过了"）
Write-Output ""
& $out $PSScriptRoot
