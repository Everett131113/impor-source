# 5 分钟陌生人测试（5.17.12 原生版）
#
# 目标：一个刚 clone 仓库、没读文档的人，跑这一条命令就能确认
#  ① 工具链能起来  ② 脚本能跑  ③ 能编出独立 exe（不需要装任何东西）
#  ④ 能把 .impor 编成 DLL 给 C 用  ⑤ 全量一致性门禁通过
#
# 用法：
#   pwsh -File tools/five_minute_check.ps1
#   pwsh -File tools/five_minute_check.ps1 -Sample 30     # conformance 只跑前 30 个用例
#
# 5.17.12 起这条链上不再需要 Python：impor.bat → impor_native.exe（Impor 自写）
# → impor\imporc.exe（Impor 自写）→ 随包 tcc → 产物 exe / dll。
# 全量 conformance 在本机约 400 s，所以总时间上限放到 900 s；只想快速验环境用 -Sample。

param(
    [int]$Sample = 0
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $Root

$Cli = Join-Path $Root "impor_native.exe"
if (-not (Test-Path -LiteralPath $Cli)) {
    throw "找不到 impor_native.exe；先在仓库根跑一次 impor.bat（它会用 impor\imporc.exe 重建自己）"
}
$Tcc = Join-Path $Root "impor\tcc\win32\x86_64-win32-tcc.exe"
if (-not (Test-Path -LiteralPath $Tcc)) { throw "找不到随包 tcc：$Tcc" }

$Steps = [System.Collections.Generic.List[object]]::new()
$Failures = 0

function Invoke-Step {
    param([string]$Name, [scriptblock]$Body)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Write-Host ""
    Write-Host ("==> " + $Name) -ForegroundColor Cyan
    try {
        & $Body
        $code = $LASTEXITCODE
        if ($null -eq $code) { $code = 0 }
        if ($code -ne 0) { throw ("退出码 " + $code) }
        $sw.Stop()
        $Steps.Add([pscustomobject]@{ Name = $Name; Ok = $true; Seconds = [math]::Round($sw.Elapsed.TotalSeconds, 2) })
        Write-Host ("    OK  " + [math]::Round($sw.Elapsed.TotalSeconds, 2) + " s") -ForegroundColor Green
    } catch {
        $sw.Stop()
        $script:Failures++
        $Steps.Add([pscustomobject]@{ Name = $Name; Ok = $false; Seconds = [math]::Round($sw.Elapsed.TotalSeconds, 2) })
        Write-Host ("    FAIL " + $_.Exception.Message) -ForegroundColor Red
    }
}

$Tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("impor_five_minute_" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Force -Path $Tmp | Out-Null

try {
    Invoke-Step "① 版本（原生 CLI）" {
        & $Cli version
    }

    Invoke-Step "② 脚本直接跑" {
        & $Cli run examples\hello.impor
    }

    Invoke-Step "③ 编出独立 exe 并运行" {
        $exe = Join-Path $Tmp "hello.exe"
        & $Cli build examples\hello.impor -o $exe
        if (-not (Test-Path -LiteralPath $exe)) { throw "没有生成 $exe" }
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "生成的 exe 运行失败" }
    }

    Invoke-Step "④ .impor 编成 DLL 给 C 链接" {
        $dll = Join-Path $Tmp "lib.dll"
        $hdr = Join-Path $Tmp "lib.h"
        & $Cli build examples\c_abi\lib.impor -o $dll --lib
        if (-not (Test-Path -LiteralPath $dll)) { throw "没有生成 $dll" }
        if (-not (Test-Path -LiteralPath $hdr)) { throw "没有生成 $hdr" }
        $demo = Join-Path $Tmp "demo.exe"
        & $Tcc "-I$Tmp" "examples\c_abi\demo.c" $dll -o $demo
        if (-not (Test-Path -LiteralPath $demo)) { throw "tcc 链接失败" }
        $out = & $demo
        Write-Host ($out -join "  ")
        if (($out -join "`n") -notmatch "add\(2, 3\) = 5") { throw "DLL 调用结果不对" }
    }

    Invoke-Step "⑤ 一致性门禁" {
        if ($Sample -gt 0) {
            & $Cli test --limit $Sample
        } else {
            & $Cli test
        }
    }
}
finally {
    Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue
}

$Total = ($Steps | Measure-Object -Property Seconds -Sum).Sum
Write-Host ""
Write-Host "---- 5 分钟陌生人测试 ----"
foreach ($s in $Steps) {
    $mark = if ($s.Ok) { "OK  " } else { "FAIL" }
    Write-Host ("  [{0}] {1,-28} {2,8:N2} s" -f $mark, $s.Name, $s.Seconds)
}
Write-Host ("  总计 {0:N2} s / 上限 900 s" -f $Total)
if ($Failures -gt 0) {
    Write-Host ("  结果：{0} 步失败" -f $Failures) -ForegroundColor Red
    exit 1
}
if ($Total -gt 900) {
    Write-Host "  结果：超时（> 900 s）" -ForegroundColor Red
    exit 1
}
Write-Host "  结果：五步全 OK（没有用到 Python）" -ForegroundColor Green
exit 0