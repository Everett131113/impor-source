# pkg install 自检：本地 registry 多版本 + 按版本约束挑版本
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_install_selftest.ps1
#
# 做法：在 %TEMP% 下造一个本地 registry（同一包 1.0.0 / 1.2.0 / 2.0.0 三个 zip）和一个临时工程，
# 把 `registry` 指向它，逐个用例跑 `impor pkg install`，断言装上的版本与退出码。
# 结束前把 registry 设置还原、把临时目录删掉。全程不联网。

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
$reg = Path-UnderTmp (Join-Path $tmpRoot "reg_$tag")
$proj = Path-UnderTmp (Join-Path $tmpRoot "proj_$tag")
$pkgs = @("1.0.0", "1.2.0", "2.0.0")
$regFile = Join-Path $root ".impor\registry.txt"
$regBak = Join-Path $tmpRoot "regbak_$tag.txt"
$hadReg = Test-Path $regFile

$pass = 0
$fail = 0

function Write-Toml($cst) {
    $t = "name = `"pubtest`"`nversion = `"0.1.0`"`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`nwebkittest = `"$cst`"`n"
    Set-Content -Path (Join-Path $proj "impor.toml") -Value $t -Encoding ascii
}
function Installed-Version {
    $f = Join-Path $proj "lib\webkittest\impor.toml"
    if (-not (Test-Path $f)) { return "" }
    $line = Select-String -Path $f -Pattern '^version' | Select-Object -First 1
    if (-not $line) { return "" }
    return ($line.Line -replace '.*"([^"]*)".*', '$1')
}
function Assert-Install($name, $cst, $arg, $expectCode, $expectVer, $mustContain) {
    Write-Toml $cst
    if ($arg) { $out = & $exe pkg install $arg 2>&1 | Out-String }
    else { $out = & $exe pkg install 2>&1 | Out-String }
    $code = $LASTEXITCODE
    $ver = Installed-Version
    $ok = $true
    if ($code -ne $expectCode) { $ok = $false; Write-Host "    ! 退出码 $code，期望 $expectCode" }
    if ($expectVer -and $ver -ne $expectVer) { $ok = $false; Write-Host "    ! 装上的是 '$ver'，期望 '$expectVer'" }
    foreach ($s in $mustContain) {
        if (-not $out.Contains($s)) { $ok = $false; Write-Host "    ! 缺少：$s" }
    }
    if ($ok) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; Write-Host ($out -replace "(?m)^", "         ") }
}

try {
    Write-Host "pkg install 自检（$root）"

    New-Item -ItemType Directory -Force -Path (Join-Path $reg "webkittest") | Out-Null
    foreach ($v in $pkgs) {
        $d = Path-UnderTmp (Join-Path $tmpRoot "pack_${tag}_$v")
        New-Item -ItemType Directory -Force -Path $d | Out-Null
        $t = "name = `"webkittest`"`nversion = `"$v`"`nentry = `"webkittest.impor`"`nsandbox_default = false`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`n"
        Set-Content -Path (Join-Path $d "impor.toml") -Value $t -Encoding ascii
        Set-Content -Path (Join-Path $d "webkittest.impor") -Value "def hello()`n    return `"v$v`"`n" -Encoding ascii
        Compress-Archive -Path (Join-Path $d "*") -DestinationPath (Join-Path $reg "webkittest\webkittest-$v.zip") -Force
        Remove-Item -LiteralPath $d -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path $proj | Out-Null
    if ($hadReg) { Copy-Item $regFile $regBak -Force }
    & $exe pkg registry $reg | Out-Null

    # 用例必须在临时工程目录里跑：pkg 靠 cwd 判断装到哪，留在 SDK 根会把测试包装进用户的 lib。
    Push-Location $proj
    try {
        Assert-Install "A 取最高           >=1.0.0 -> 2.0.0" ">=1.0.0" "" 0 "2.0.0" @("约束 >=1.0.0")
        Assert-Install "B 上限约束         <2.0.0 -> 1.2.0"  "<2.0.0"  "" 0 "1.2.0" @()
        Assert-Install "C 精确约束         ==1.0.0 -> 1.0.0" "==1.0.0" "" 0 "1.0.0" @()
        Assert-Install "D 无解报错         >3.0.0 一个都不满足"   ">3.0.0"  "" 1 ""      @("没有一个满足 >3.0.0", "可用：1.0.0 1.2.0 2.0.0")
        Assert-Install "E 命令行优先       toml 写 >=1.0.0，命令行 @==1.0.0" ">=1.0.0" "webkittest@==1.0.0" 0 "1.0.0" @("约束 ==1.0.0")
        Assert-Install "F 已装不满足会重装 >=1.2.0，装着 1.0.0" ">=1.2.0" "" 0 "2.0.0" @("本次补装 1")

        # 装完跑一次 check：工程里的锁与依赖都该是绿的
        $out = & $exe pkg check 2>&1 | Out-String
        $code = $LASTEXITCODE
        if ($code -eq 0 -and $out.Contains("1 项版本约束满足")) { $pass++; Write-Host "  [OK]   G 装完 check      退出 0，约束满足" }
        else { $fail++; Write-Host "  [FAIL] G 装完 check"; Write-Host ($out -replace "(?m)^", "         ") }
    }
    finally { Pop-Location }
}
finally {
    if ($hadReg) { Copy-Item $regBak $regFile -Force }
    else { Remove-Item -LiteralPath $regFile -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $regBak -Force -ErrorAction SilentlyContinue
    foreach ($p in @($reg, $proj)) {
        if ($p.StartsWith($tmpRoot + '\')) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    }
    # install 会把包产物留在 <SDK>\.impor\artifacts，测试包的要扫掉，别留在用户机器上。
    $arts = Join-Path $root ".impor\artifacts"
    if (Test-Path $arts) {
        Get-ChildItem -LiteralPath $arts -Filter "webkittest-*.zip" -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ""
Write-Host "结果：$pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 }
exit 0
