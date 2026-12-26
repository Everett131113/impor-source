# pkg deprecate / unpublish 自检：弃用标记与撤版
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_dep_selftest.ps1
#
# 做法：在 %TEMP% 造一个空源 + 一个包工程（dplib）+ 一个使用方工程，
# 验证：发版 → 标记弃用（索引第 5 列）→ 装的时候被提醒 → 升版保留标记 →
# 重扫索引不丢标记 → 清除标记 → 撤版（删行 + 删 zip）→ 三种错误路径。
# 结束前还原 registry、删临时目录、扫掉测试产物。全程不联网。

$ErrorActionPreference = "Stop"

if (-not $env:TEMP -or $env:TEMP.Trim().Length -lt 3) { Write-Host "[FAIL] TEMP 为空"; exit 1 }
$tmpRoot = [System.IO.Path]::GetFullPath($env:TEMP).TrimEnd('\')
if ($tmpRoot -match '^[A-Za-z]:$' -or $tmpRoot.Length -lt 4) { Write-Host "[FAIL] TEMP 路径异常：$tmpRoot"; exit 1 }

$root = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$exe = Join-Path $root "impor_native.exe"
if (-not (Test-Path $exe)) { Write-Host "[FAIL] 找不到 impor_native.exe"; exit 1 }

function Path-UnderTmp($p) {
    $full = [System.IO.Path]::GetFullPath($p).TrimEnd('\')
    if (-not $full.StartsWith($tmpRoot + '\', [System.StringComparison]::OrdinalIgnoreCase)) { throw "拒绝操作不在 TEMP 下的路径：$full" }
    return $full
}

$tag = [guid]::NewGuid().ToString("N").Substring(0, 8)
$reg = Path-UnderTmp (Join-Path $tmpRoot "depreg_$tag")
$pk = Path-UnderTmp (Join-Path $tmpRoot "deppk_$tag")
$use = Path-UnderTmp (Join-Path $tmpRoot "depuse_$tag")
$regFile = Join-Path $root ".impor\registry.txt"
$regBak = Join-Path $tmpRoot "depregbak_$tag.txt"
$hadReg = Test-Path $regFile

$pass = 0
$fail = 0
function Assert-True($name, $cond, $detail) {
    if ($cond) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; if ($detail) { Write-Host ($detail -replace "(?m)^", "         ") } }
}
function Set-Ver($ver) {
    $t = "name = `"dplib`"`nversion = `"$ver`"`nentry = `"dplib.impor`"`n"
    Set-Content -Path (Join-Path $pk "impor.toml") -Value $t -Encoding ascii
}
function Idx { 
    $f = Join-Path $reg "index.txt"
    if (-not (Test-Path $f)) { return @() }
    return @(Get-Content $f | Where-Object { $_.Trim() -ne "" -and -not $_.Trim().StartsWith("#") })
}
function IdxLine($nm, $ver) {
    return (Idx | Where-Object { $_.StartsWith("$nm|$ver|") } | Select-Object -First 1)
}

try {
    Write-Host "pkg deprecate / unpublish 自检（$root）"
    New-Item -ItemType Directory -Force -Path $reg, $pk, $use | Out-Null
    if ($hadReg) { Copy-Item $regFile $regBak -Force }
    & $exe pkg registry $reg | Out-Null

    Set-Ver "1.0.0"
    Set-Content -Path (Join-Path $pk "dplib.impor") -Value "def dp()`n    return 0`n" -Encoding ascii
    Push-Location $pk
    try {
        & $exe pkg publish | Out-Null
    }
    finally { Pop-Location }

    # ---- A 标记弃用：索引第 5 列 ----
    Push-Location $pk
    try {
        $outA = & $exe pkg deprecate "dplib@1.0.0" 有安全漏洞请升级 2>&1 | Out-String
        $lineA = IdxLine "dplib" "1.0.0"
        Assert-True "A 标记弃用      索引第 5 列写上弃用消息（索引 7 列）" `
            ($LASTEXITCODE -eq 0 -and $lineA -and $lineA.Split("|").Count -eq 7 -and $lineA.Split("|")[4] -eq "有安全漏洞请升级") ($outA + "`n" + $lineA)
    }
    finally { Pop-Location }

    # ---- B 装的时候被提醒（照样能装） ----
    $t = "name = `"use`"`nversion = `"0.1.0`"`n`n[dependencies]`ndplib = `">=1.0.0`"`n"
    Set-Content -Path (Join-Path $use "impor.toml") -Value $t -Encoding ascii
    Push-Location $use
    try {
        $outB = & $exe pkg install dplib 2>&1 | Out-String
        $instB = Test-Path (Join-Path $use "lib\dplib\impor.toml")
        Assert-True "B 安装提醒      install 提示已弃用、但仍装上" `
            ($LASTEXITCODE -eq 0 -and $outB.Contains("已被标记弃用") -and $instB) $outB
    }
    finally { Pop-Location }

    # ---- C 升版：旧版本的标记保留 ----
    Push-Location $pk
    try {
        Set-Ver "1.1.0"
        & $exe pkg publish 2>&1 | Out-Null
        $lineC1 = IdxLine "dplib" "1.0.0"
        $lineC2 = IdxLine "dplib" "1.1.0"
        Assert-True "C 升版保留     1.0.0 仍带标记、1.1.0 干净" `
            ((Idx).Count -eq 2 -and $lineC1.Split("|").Count -eq 7 -and $lineC1.Split("|")[4] -eq "有安全漏洞请升级" -and $lineC2.Split("|").Count -eq 7 -and $lineC2.Split("|")[4] -eq "") ($lineC1 + "`n" + $lineC2)
    }
    finally { Pop-Location }

    # ---- D 重扫索引不丢标记 ----
    $outD = & $exe pkg index $reg 2>&1 | Out-String
    $lineD = IdxLine "dplib" "1.0.0"
    Assert-True "D index 重扫   弃用消息被继承下来" `
        ($LASTEXITCODE -eq 0 -and $lineD.Contains("|有安全漏洞请升级")) ($outD + "`n" + $lineD)

    # ---- E 清除标记 ----
    Push-Location $pk
    try {
        $outE = & $exe pkg deprecate dplib 2>&1 | Out-String
        $lineE = IdxLine "dplib" "1.0.0"
        Assert-True "E 清除标记     第 5 列清空（索引仍是 7 列）" `
            ($LASTEXITCODE -eq 0 -and $lineE -and $lineE.Split("|").Count -eq 7 -and $lineE.Split("|")[4] -eq "" -and $outE.Contains("已清除弃用标记")) ($outE + "`n" + $lineE)
    }
    finally { Pop-Location }

    # ---- F 撤版：删索引行 + 删 zip ----
    Push-Location $pk
    try {
        $zipF = Join-Path $reg "dplib\dplib-1.0.0.zip"
        $beforeF = Test-Path $zipF
        $outF = & $exe pkg unpublish "dplib@1.0.0" 2>&1 | Out-String
        Assert-True "F 撤版         索引剩 1 行、zip 已删" `
            ($LASTEXITCODE -eq 0 -and $beforeF -and (Idx).Count -eq 1 -and -not (Test-Path $zipF)) $outF
    }
    finally { Pop-Location }

    # ---- G 三种错误路径 ----
    Push-Location $pk
    try {
        $outG1 = & $exe pkg unpublish dplib 2>&1 | Out-String
        $c1 = $LASTEXITCODE
        $outG2 = & $exe pkg deprecate "dplib@9.9.9" 坏的 2>&1 | Out-String
        $c2 = $LASTEXITCODE
        & $exe pkg registry "https://example.github.io/reg" | Out-Null
        $outG3 = & $exe pkg deprecate dplib 远程 2>&1 | Out-String
        $c3 = $LASTEXITCODE
        Assert-True "G 错误路径     缺版本/缺版本号/远程源 都退出 1" `
            ($c1 -eq 1 -and $outG1.Contains("必须写明版本") -and $c2 -eq 1 -and $outG2.Contains("源上没有 dplib 9.9.9") -and $c3 -eq 1 -and $outG3.Contains("静态托管源不能直接改")) `
            ($outG1 + $outG2 + $outG3)
    }
    finally {
        Pop-Location
        & $exe pkg registry $reg | Out-Null
    }
}
finally {
    if ($hadReg) { Copy-Item $regBak $regFile -Force }
    else { Remove-Item -LiteralPath $regFile -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $regBak -Force -ErrorAction SilentlyContinue
    foreach ($p in @($reg, $pk, $use)) {
        if ($p.StartsWith($tmpRoot + '\')) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    }
    $arts = Join-Path $root ".impor\artifacts"
    if (Test-Path $arts) {
        Get-ChildItem -LiteralPath $arts -Filter "dplib-*.zip" -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ""
Write-Host "结果：$pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 }
exit 0
