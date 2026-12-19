# build64.ps1 —— 已并入 build.ps1（-Arch 64 现在是默认值）
#
# 保留这个文件只为不打断旧命令与旧文档：它一行逻辑都不做，转发给 build.ps1。
# 真正的构建逻辑、编译器选择、PE 头断言都在 build.ps1 里，别再往这里加东西。
#
#   .\build64.ps1               等同于 .\build.ps1 -Arch 64
#   .\build64.ps1 -NoTest       等同于 .\build.ps1 -Arch 64 -NoTest
#   .\build64.ps1 -Compiler zig 等同于 .\build.ps1 -Arch 64 -Compiler zig
#
# 2026-12-18：64 位成了默认发行架构，产物从 build64\ 搬回 build\（路径不变，
# 下游 dist / 密封包 / CI / parity 全部自动跟着走），32 位基线挪到 build32\。

param(
    [switch]$NoTest,
    [ValidateSet('tcc', 'zig')]
    [string]$Compiler = 'tcc',
    [string]$Zig = ''
)

# 2026-12-19：修参数转发。原来写的是
#   $fwd = @('-Arch', '64', '-Compiler', $Compiler)
#   & build.ps1 @fwd
# 数组 splat 是**按位置**传值，不解析 -Name 对，于是 build.ps1 的 $Arch 收到字符串
# "-Arch"、$Compiler 收到字符串 "-Compiler"，ValidateSet 直接把它拦下来：
#   Cannot validate argument on parameter 'Compiler'.
#   The argument "-Compiler" does not belong to the set "tcc, zig".
# 用哈希表 splat 才对：键是参数名，值才是值。

$fwd = @{
    Arch     = 64
    Compiler = $Compiler
    NoTest   = [bool]$NoTest
}
if ($Zig) { $fwd['Zig'] = $Zig }

Write-Host '[提示] build64.ps1 已并入 build.ps1，本脚本转发到 build.ps1 -Arch 64' -ForegroundColor Yellow
& (Join-Path $PSScriptRoot 'build.ps1') @fwd
exit $LASTEXITCODE
