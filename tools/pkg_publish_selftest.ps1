# pkg publish / outdated / update 自检：发版闭环
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_publish_selftest.ps1
#
# 做法：在 %TEMP% 造一个空源、一个包工程（myplib）和一个使用方工程（use），
# registry 指向那个源，验证：发版 → 版本号不可重用 → 升版 → 别人装到 → outdated → update。
# 结束前还原 registry、删临时目录、扫掉测试包产物。全程不联网。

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
$reg = Path-UnderTmp (Join-Path $tmpRoot "pubreg_$tag")
$pk = Path-UnderTmp (Join-Path $tmpRoot "pubpk_$tag")
$use = Path-UnderTmp (Join-Path $tmpRoot "pubuse_$tag")
$regFile = Join-Path $root ".impor\registry.txt"
$regBak = Join-Path $tmpRoot "pubregbak_$tag.txt"
$hadReg = Test-Path $regFile

$pass = 0
$fail = 0

function Write-PkgToml($ver) {
    $t = "name = `"myplib`"`nversion = `"$ver`"`nentry = `"myplib.impor`"`nsandbox_default = false`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`n"
    Set-Content -Path (Join-Path $pk "impor.toml") -Value $t -Encoding ascii
    Set-Content -Path (Join-Path $pk "myplib.impor") -Value "def hi()`n    return `"v$ver`"`n" -Encoding ascii
}
function Read-Version($toml) {
    if (-not (Test-Path $toml)) { return "" }
    $l = Select-String -Path $toml -Pattern '^version' | Select-Object -First 1
    if (-not $l) { return "" }
    return ($l.Line -replace '.*"([^"]*)".*', '$1')
}
function Index-Lines { 
    $f = Join-Path $reg "index.txt"
    if (-not (Test-Path $f)) { return @() }
    return @(Get-Content $f | Where-Object { $_.Trim() -ne "" -and -not $_.Trim().StartsWith("#") })
}
function Assert-True($name, $cond, $detail) {
    if ($cond) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; if ($detail) { Write-Host ($detail -replace "(?m)^", "         ") } }
}

try {
    Write-Host "pkg publish 自检（$root）"
    New-Item -ItemType Directory -Force -Path $reg | Out-Null
    New-Item -ItemType Directory -Force -Path $pk | Out-Null
    New-Item -ItemType Directory -Force -Path $use | Out-Null
    # 包工程里放一个 lib，验证它不会被打进 zip
    New-Item -ItemType Directory -Force -Path (Join-Path $pk "lib\junk") | Out-Null
    Set-Content -Path (Join-Path $pk "lib\junk\x.impor") -Value "def no()`n    return 0`n" -Encoding ascii
    if ($hadReg) { Copy-Item $regFile $regBak -Force }
    & $exe pkg registry $reg | Out-Null

    Push-Location $pk
    try {
        # ---- A 首次发版 ----
        Write-PkgToml "1.0.0"
        $outA = & $exe pkg publish 2>&1 | Out-String
        $codeA = $LASTEXITCODE
        $zipA = Join-Path $reg "myplib\myplib-1.0.0.zip"
        $listing = ""
        if (Test-Path $zipA) { $listing = (& tar -tf $zipA 2>&1 | Out-String) }
        $clean = ($listing -notmatch '(^|/)lib/' -and $listing.Contains("impor.toml"))
        Assert-True "A 首次发版      zip 生成、索引 1 行、不含 lib" `
            ($codeA -eq 0 -and (Test-Path $zipA) -and (Index-Lines).Count -eq 1 -and $clean) ($outA + $listing)

        # ---- B 同版本重发被拒，且源里的 zip 不被覆盖 ----
        $before = (Get-Item $zipA).Length
        $outB = & $exe pkg publish 2>&1 | Out-String
        $codeB = $LASTEXITCODE
        $after = (Get-Item $zipA).Length
        Assert-True "B 重发被拒      版本号不可重用，zip 未被覆盖" `
            ($codeB -eq 1 -and $outB.Contains("已经在源里") -and $before -eq $after) $outB

        # ---- C 升版 1.1.0 ----
        Write-PkgToml "1.1.0"
        $outC = & $exe pkg publish 2>&1 | Out-String
        $codeC = $LASTEXITCODE
        Assert-True "C 升版发布      索引 2 行、1.0.0 与 1.1.0 都在" `
            ($codeC -eq 0 -and (Index-Lines).Count -eq 2 -and ((Index-Lines) -join "`n").Contains("myplib|1.1.0|")) $outC
    }
    finally { Pop-Location }

    # ---- D 使用方按约束装到 ----
    $t = "name = `"use`"`nversion = `"0.1.0`"`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`nmyplib = `">=1.1.0`"`n"
    Set-Content -Path (Join-Path $use "impor.toml") -Value $t -Encoding ascii
    Push-Location $use
    try {
        $outD = & $exe pkg install myplib 2>&1 | Out-String
        $verD = Read-Version (Join-Path $use "lib\myplib\impor.toml")
        Assert-True "D 别人装上       @>=1.1.0 -> 1.1.0" ($LASTEXITCODE -eq 0 -and $verD -eq "1.1.0") $outD

        # ---- E 老版本能被 outdated 看见 ----
        $f = Join-Path $use "lib\myplib\impor.toml"
        (Get-Content $f -Raw) -replace 'version = "1.1.0"', 'version = "1.0.0"' | Set-Content $f -NoNewline -Encoding ascii
        $outE = & $exe pkg outdated 2>&1 | Out-String
        Assert-True "E outdated      1.0.0 -> 1.1.0" ($LASTEXITCODE -eq 0 -and $outE.Contains("1.0.0 -> 1.1.0") -and $outE.Contains("1 个包可升级")) $outE

        # ---- F update 升上去 ----
        $outF = & $exe pkg update 2>&1 | Out-String
        $verF = Read-Version $f
        $outF2 = & $exe pkg outdated 2>&1 | Out-String
        Assert-True "F update        升到 1.1.0，再 outdated 说最新" `
            ($LASTEXITCODE -eq 0 -and $verF -eq "1.1.0" -and $outF2.Contains("全部是最新可装版本")) ($outF + $outF2)
    }
    finally { Pop-Location }

    # ---- G 远程源不许直接 publish ----
    Push-Location $pk
    try {
        & $exe pkg registry "https://example.github.io/reg" | Out-Null
        $outG = & $exe pkg publish 2>&1 | Out-String
        Assert-True "G 远程源被拒    静态托管写不了，提示先发本地" ($LASTEXITCODE -eq 1 -and $outG.Contains("静态托管源不能直接写")) $outG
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
    # 装测试包会在 <SDK>\.impor\artifacts 留 myplib-*.zip，扫掉
    $arts = Join-Path $root ".impor\artifacts"
    if (Test-Path $arts) {
        Get-ChildItem -LiteralPath $arts -Filter "myplib-*.zip" -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ""
Write-Host "结果：$pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 }
exit 0
