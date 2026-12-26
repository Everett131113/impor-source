# pkg check 自检：版本约束 / 缺失 / 冲突 / 互相依赖环
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_check_selftest.ps1
#
# 做法：临时改写 lib\filekit 与 lib\argkit 的 impor.toml，跑 impor_native.exe pkg check，
# 断言输出与退出码，最后用备份还原并校验哈希。全程只动这两个 toml，别的不碰。

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
$exe  = Join-Path $root "impor_native.exe"
$lib  = Join-Path $root "lib"
if (-not (Test-Path $exe)) { Write-Host "[FAIL] 找不到 impor_native.exe"; exit 1 }

$targets = @("webkit", "filekit", "argkit")
$bak = Join-Path $env:TEMP ("pkgsel_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $bak | Out-Null

function Save-All {
    foreach ($p in $targets) {
        Copy-Item (Join-Path $lib "$p\impor.toml") (Join-Path $bak "$p.toml") -Force
    }
}
function Restore-All {
    foreach ($p in $targets) {
        Copy-Item (Join-Path $bak "$p.toml") (Join-Path $lib "$p\impor.toml") -Force
    }
}
function Write-Toml($pkg, $deps) {
    $h = "name = `"$pkg`"`nversion = `"1.0.0`"`nentry = `"$pkg.impor`"`nsandbox_default = false`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`n"
    Set-Content -Path (Join-Path $lib "$pkg\impor.toml") -Value ($h + $deps) -Encoding ascii
}

$pass = 0
$fail = 0
function Assert-Case($name, $expectCode, $mustContain, $mustNotContain) {
    $out = & $exe pkg check 2>&1 | Out-String
    $code = $LASTEXITCODE
    $ok = $true
    if ($code -ne $expectCode) { $ok = $false; Write-Host "    ! 退出码 $code，期望 $expectCode" }
    foreach ($s in $mustContain) {
        if (-not $out.Contains($s)) { $ok = $false; Write-Host "    ! 缺少：$s" }
    }
    foreach ($s in $mustNotContain) {
        if ($out.Contains($s)) { $ok = $false; Write-Host "    ! 不该出现：$s" }
    }
    if ($ok) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; Write-Host ($out -replace "(?m)^", "         ") }
}

try {
    Save-All
    Write-Host "pkg check 自检（$root）"

    Restore-All
    Write-Toml "filekit" "webkit = `">=1.0.0`"`n"
    Assert-Case "A 约束满足          filekit -> webkit >=1.0.0" 0 @("1 项版本约束满足", "无缺失、无冲突") @("x filekit")

    Restore-All
    Write-Toml "filekit" "webkit = `">=2.0.0`"`n"
    Assert-Case "B 版本不满足        filekit -> webkit >=2.0.0" 1 @("filekit 要 webkit >=2.0.0，实际 1.0.0") @()

    Restore-All
    Write-Toml "filekit" "nosuchpkg = `">=1.0.0`"`n"
    Assert-Case "C 缺包              filekit -> nosuchpkg" 1 @("找不到这个包") @()

    Restore-All
    Write-Toml "filekit" "webkit = `">=2.0.0`"`n"
    Write-Toml "argkit"  "webkit = `"<=0.9.0`"`n"
    Assert-Case "D 同包多约束冲突    webkit 被要求 >=2.0.0 与 <=0.9.0" 1 @("冲突：webkit 被要求", "实际 1.0.0") @()

    Restore-All
    Write-Toml "filekit" "webkit = `">=1.0.0`"`n"
    Write-Toml "webkit"  "filekit = `">=1.0.0`"`n"
    Assert-Case "E 两包互相依赖      filekit <-> webkit" 1 @("循环依赖：filekit <-> webkit") @()

    Restore-All
    Assert-Case "F 还原后回归        无依赖声明即通过" 0 @("没有任何依赖声明") @()

    # ---- 锁文件：L 一致 / M 版本漂移 / N 内容被改 / O 锁里的包不见了 ----
    $lockPath = Join-Path $root "impor.lock"
    $lockBak = Join-Path $bak "impor.lock.bak"
    $hadLock = Test-Path $lockPath
    if ($hadLock) { Copy-Item $lockPath $lockBak -Force }

    Restore-All
    & $exe pkg lock | Out-Null
    Assert-Case "L 锁与 lib 一致      pkg lock 之后立刻 check" 0 @("锁与 lib 一致") @()

    $fkToml = Join-Path $lib "filekit\impor.toml"
    Copy-Item $fkToml (Join-Path $bak "fk.toml") -Force
    (Get-Content $fkToml -Raw) -replace 'version = "1\.0\.0"', 'version = "1.0.1"' | Set-Content $fkToml -Encoding ascii
    Assert-Case "M 锁版本漂移        lib 里改了版本但没重新 lock" 1 @("锁 filekit 1.0.0，实际 1.0.1") @()
    Copy-Item (Join-Path $bak "fk.toml") $fkToml -Force

    $wkSrc = Join-Path $lib "webkit\webkit.impor"
    Copy-Item $wkSrc (Join-Path $bak "wk.impor") -Force
    Add-Content $wkSrc "`n# tamper by selftest" -Encoding ascii
    Assert-Case "N 包内容被改        webkit.impor 追加一行" 1 @("内容 sha256 不符") @()
    Copy-Item (Join-Path $bak "wk.impor") $wkSrc -Force

    Rename-Item (Join-Path $lib "argkit") "argkit_moved"
    Assert-Case "O 锁里的包不见了    argkit 临时改名" 1 @("锁里锁着 argkit") @()
    Rename-Item (Join-Path $lib "argkit_moved") "argkit"

    if ($hadLock) { Copy-Item $lockBak $lockPath -Force }
    else { Remove-Item $lockPath -Force -ErrorAction SilentlyContinue }

    Restore-All
    Write-Toml "filekit" "webkit = `"<2.0.0`"`nargkit = `"==1.0.0`"`n"
    Assert-Case "I 运算符合集        < 与 ==" 0 @("2 项版本约束满足") @()

    Restore-All
    Write-Toml "filekit" "webkit = `"!=1.0.0`"`n"
    Assert-Case "J != 命中失败       webkit !=1.0.0 但实际就是 1.0.0" 1 @("filekit 要 webkit !=1.0.0，实际 1.0.0") @()

    Restore-All
    Write-Toml "filekit" "webkit = `"1.0`"`n"
    Assert-Case "K 裸版本补零        1.0 等价 1.0.0" 0 @("1 项版本约束满足") @()

    # H：项目作用域。项目自己 ./lib 为空，依赖的包在 SDK 的 lib 里，应能跨目录找到。
    Restore-All
    $tmpProj = Join-Path $env:TEMP ("pkgproj_" + [guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force -Path $tmpProj | Out-Null
    Set-Content -Path (Join-Path $tmpProj "impor.toml") -Encoding ascii -Value "name = `"demoproj`"`nversion = `"0.1.0`"`n`n[dependencies]`nwebkit = `">=1.0.0`"`nfilekit = `">=1.0.0`"`n"
    Push-Location $tmpProj
    try {
        Assert-Case "H 项目作用域        项目 impor.toml 依赖 SDK lib 里的包" 0 @("2 项版本约束满足") @()
    }
    finally {
        Pop-Location
        Remove-Item $tmpProj -Recurse -Force -ErrorAction SilentlyContinue
    }

    $dirty = 0
    foreach ($p in $targets) {
        $a = (Get-FileHash (Join-Path $lib "$p\impor.toml")).Hash
        $b = (Get-FileHash (Join-Path $bak "$p.toml")).Hash
        if ($a -ne $b) { $dirty++; Write-Host "  [FAIL] $p\impor.toml 没还原干净" }
    }
    if ($dirty -eq 0) { $pass++; Write-Host "  [OK]   G 三个 toml 哈希与自检前一致" }
}
finally {
    Restore-All
    Remove-Item $bak -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host ""
Write-Host "结果：$pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 }
exit 0
