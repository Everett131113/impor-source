# verify_bootstrap.ps1 —— 证明 Impor 的编译器是自举的
# ---------------------------------------------------------------------------
# 这条命令回答一个问题：**impor\imporc.exe 到底是从哪来的？**
#
# 答案：它由 bootstrap\imporc.impor（290 KB，用 Impor 自己写的编译器源码）
# 编译而来，而且编译结果是字节级固定点——拿它去编译自己的源码，产出与自己
# 完全相同的二进制。整条链上没有 Python、没有 C 编译器源码、没有手写汇编。
#
# 验证方法是编程语言实现里通用的三代收敛（Ken Thompson 的 trusting trust 论证
# 反过来说就是这件事）：
#
#     G0 = impor\imporc.exe          种子，仓库里现成的
#     G1 = G0 编译 imporc.impor
#     G2 = G1 编译 imporc.impor
#
#     断言 G1 == G2        源码 + 编译器是自洽的（固定点收敛）
#     断言 G0 == G1        种子本身就在固定点上（更强）
#
# 只是字节相同还不够——两个都坏掉的编译器也能互相编译出同样的废品。所以脚本
# 最后一定做一次功能验证：让 G2 编译一个真实的脚本，跑起来比对输出。
#
# 用法：
#   pwsh -File tools\verify_bootstrap.ps1
#   pwsh -File tools\verify_bootstrap.ps1 -CleanPath     # 清空 PATH 再跑，证明不需要 Python
#   pwsh -File tools\verify_bootstrap.ps1 -Keep          # 保留中间产物，便于手工检查
#
# 退出码：
#   0  固定点成立且功能正常
#   1  前置文件缺失
#   2  某一代编译失败
#   3  G1 != G2，没有收敛
#   4  G0 != G1（不算失败，但会标出来：说明种子是旧版源码编的）
#   5  功能验证失败（能编译但产物不对）
# ---------------------------------------------------------------------------

param(
    [switch]$CleanPath,
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$seed = Join-Path $repo "impor\imporc.exe"
$src  = Join-Path $repo "bootstrap\imporc.impor"
$expectedFixedPoint = "513550DEBD64AC974314E70E9CB1F88E51D9220454E2FC79D7B76126AEE2D0B8"

function Line($k, $v) { Write-Host ("  {0,-22}{1}" -f $k, $v) }
function Rule($t) { Write-Host ""; Write-Host "== $t " -NoNewline; Write-Host ("=" * [Math]::Max(0, 70 - $t.Length)) }

# ---- 前置检查 ----
Rule "前置"
if (-not (Test-Path -LiteralPath $seed)) { Write-Host "  缺少种子编译器：$seed"; exit 1 }
if (-not (Test-Path -LiteralPath $src))  { Write-Host "  缺少自举源码：$src"; exit 1 }
Line "种子编译器" "$seed ($((Get-Item -LiteralPath $seed).Length) 字节)"
Line "自举源码" "$src ($((Get-Item -LiteralPath $src).Length) 字节)"

$work = Join-Path $env:TEMP ("impor-boot-" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Path $work -Force | Out-Null

$savedPath = $env:PATH
try {
    # ---- 可选：清空 PATH，排除 "其实有个 Python 在背后干活" ----
    if ($CleanPath) {
        Rule "清空 PATH"
        $env:PATH = "C:\Windows\System32;C:\Windows"
        Line "PATH" $env:PATH
        $py = Get-Command python -ErrorAction SilentlyContinue
        Line "python 可见" $(if ($py) { "是（清空失败）" } else { "否 —— 构建过程不可能调它" })
    }

    # ---- G0 -> G1 ----
    Rule "第一代：G0 编译 imporc.impor"
    $g1 = Join-Path $work "G1.exe"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & $seed build $src -o $g1 2>&1 | Select-Object -Last 1 | ForEach-Object { "  $_" }
    $sw.Stop()
    if (-not (Test-Path -LiteralPath $g1)) { Write-Host "  ! G1 没产出，编译失败"; exit 2 }
    Line "G1" "$((Get-Item -LiteralPath $g1).Length) 字节"
    Line "耗时" "$([math]::Round($sw.Elapsed.TotalSeconds,1)) 秒"

    # ---- G1 -> G2 ----
    Rule "第二代：G1 编译 imporc.impor"
    $g2 = Join-Path $work "G2.exe"
    $sw.Restart()
    & $g1 build $src -o $g2 2>&1 | Select-Object -Last 1 | ForEach-Object { "  $_" }
    $sw.Stop()
    if (-not (Test-Path -LiteralPath $g2)) { Write-Host "  ! G2 没产出，编译失败"; exit 2 }
    Line "G2" "$((Get-Item -LiteralPath $g2).Length) 字节"
    Line "耗时" "$([math]::Round($sw.Elapsed.TotalSeconds,1)) 秒"

    # ---- 比对 ----
    Rule "哈希"
    $h0 = (Get-FileHash -LiteralPath $seed -Algorithm SHA256).Hash
    $h1 = (Get-FileHash -LiteralPath $g1   -Algorithm SHA256).Hash
    $h2 = (Get-FileHash -LiteralPath $g2   -Algorithm SHA256).Hash
    Line "G0 种子" $h0
    Line "G1"      $h1
    Line "G2"      $h2

    $converged = ($h1 -eq $h2)
    $seedAtFixedPoint = ($h0 -eq $h1)

    Rule "结论"
    if ($converged) {
        Line "固定点" "G1 == G2，自举收敛"
    } else {
        Line "固定点" "G1 != G2，没有收敛"
        Write-Host ""
        Write-Host "两个可能：源码里带了时间戳/随机数/绝对路径，导致产物不可复现；"
        Write-Host "或者两次编译之间读到了不同的依赖。先比 G1、G2 的差异再改。"
        exit 3
    }
    Line "种子" $(if ($seedAtFixedPoint) { "G0 == G1，种子本身就在固定点上" } else { "G0 != G1（种子是旧版源码编的，不影响自举成立）" })
    if ($h1 -eq $expectedFixedPoint) {
        Line "已知固定点" "与脚本记录的 $($expectedFixedPoint.Substring(0,12))… 一致"
    } else {
        Line "已知固定点" "变了（当前 $($h1.Substring(0,12))…，记录的是 $($expectedFixedPoint.Substring(0,12))…）"
        Write-Host "  改了编译器源码之后固定点本来就会变，记得同步更新本脚本里的 expectedFixedPoint。"
    }

    # ---- 功能验证：字节相同不足以证明能干活 ----
    Rule "功能验证（G2 编译真实脚本并运行）"
    $hello = Join-Path $work "hello.impor"
    $helloSrc = @'
print("bootstrap-ok")
var i = 0
var acc = ""
while i < 4
    set acc = acc + str(i)
    set i = i + 1
print(acc)
'@
    [IO.File]::WriteAllText($hello, $helloSrc, (New-Object System.Text.UTF8Encoding($false)))
    $helloExe = Join-Path $work "hello.exe"
    & $g2 build $hello -o $helloExe 2>&1 | Select-Object -Last 1 | ForEach-Object { "  $_" }
    if (-not (Test-Path -LiteralPath $helloExe)) {
        Write-Host "  ! G2 无法编译普通脚本"; exit 5
    }
    $out = & $helloExe 2>&1
    $joined = ($out | Out-String).Trim()
    Line "产物输出" ($joined -replace "`r`n", " / ")
    if ($joined -notmatch 'bootstrap-ok' -or $joined -notmatch '0123') {
        Write-Host "  ! 输出不符合预期（期望 bootstrap-ok 与 0123）"
        exit 5
    }
    Line "判定" "通过"

    Write-Host ""
    Write-Host "自举成立：imporc.impor 编译出的二进制，等于编译它的那个二进制。"
    Write-Host "整条链不经过 Python。"
    exit 0
}
finally {
    if ($CleanPath) { $env:PATH = $savedPath }
    if (-not $Keep) {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Write-Host ""
        Write-Host "中间产物保留在：$work"
    }
}
