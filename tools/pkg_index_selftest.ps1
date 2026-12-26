# pkg registry 索引自检：index.txt 生成 / 远端按索引选版本 / sha256 拦截 / 回退 / check --no-hash
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_index_selftest.ps1
#
# 做法：在 %TEMP% 下造一个带三个版本的 registry，用 python -m http.server 把它当"静态远端源"，
# 再把 registry 指向 http://127.0.0.1:<port>，验证 install 走索引挑版本、按 sha256 校验。
# 没有 python 时远程用例记 SKIP（本地用例照跑）。全程不联网。
# 结束前还原 registry、杀 http 进程、删临时目录、扫掉测试包产物。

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
$reg = Path-UnderTmp (Join-Path $tmpRoot "idxreg_$tag")
$proj = Path-UnderTmp (Join-Path $tmpRoot "idxproj_$tag")
$pkgs = @("1.0.0", "1.2.0", "2.0.0")
$regFile = Join-Path $root ".impor\registry.txt"
$regBak = Join-Path $tmpRoot "idxregbak_$tag.txt"
$hadReg = Test-Path $regFile

$pass = 0
$fail = 0
$skip = 0
$srv = $null
$lport = 0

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
# 跑一条命令并断言退出码 / 关键片段 / 装上的版本
function Assert-Run($name, $expectCode, $expectVer, $mustContain, $argv) {
    $out = & $exe @argv 2>&1 | Out-String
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
    return $out
}
function Assert-True($name, $cond, $detail) {
    if ($cond) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; if ($detail) { Write-Host "         $detail" } }
}

try {
    Write-Host "pkg 索引自检（$root）"

    # ---- 造 registry：一个包三个版本 ----
    New-Item -ItemType Directory -Force -Path (Join-Path $reg "webkittest") | Out-Null
    foreach ($v in $pkgs) {
        $d = Path-UnderTmp (Join-Path $tmpRoot "idxpack_${tag}_$v")
        New-Item -ItemType Directory -Force -Path $d | Out-Null
        $t = "name = `"webkittest`"`nversion = `"$v`"`nentry = `"webkittest.impor`"`nsandbox_default = false`n`n[module_search_paths]`npaths = [`".`"]`n`n[dependencies]`n"
        Set-Content -Path (Join-Path $d "impor.toml") -Value $t -Encoding ascii
        Set-Content -Path (Join-Path $d "webkittest.impor") -Value "def hello()`n    return `"v$v`"`n" -Encoding ascii
        Compress-Archive -Path (Join-Path $d "*") -DestinationPath (Join-Path $reg "webkittest\webkittest-$v.zip") -Force
        Remove-Item -LiteralPath $d -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path $proj | Out-Null
    if ($hadReg) { Copy-Item $regFile $regBak -Force }
    Write-Toml ">=1.2.0"

    Push-Location $proj
    try {
        # ---- A 本地生成索引 ----
        $outA = & $exe pkg index $reg 2>&1 | Out-String
        $codeA = $LASTEXITCODE
        $idx = Join-Path $reg "index.txt"
        $rows = @()
        if (Test-Path $idx) { $rows = @(Get-Content $idx | Where-Object { $_.Trim() -ne "" -and -not $_.Trim().StartsWith("#") }) }
        $shapeOk = $true
        foreach ($r in $rows) {
            $p = $r.Split("|")
            if ($p.Count -lt 4 -or $p[2] -notmatch '^[0-9a-f]{64}$' -or $p[3] -notmatch '\.zip$') { $shapeOk = $false }
        }
        Assert-True "A 生成索引      3 行、每行 4 段、sha 64 位" ($codeA -eq 0 -and $rows.Count -eq 3 -and $shapeOk) ($rows -join "`n")

        # ---- B avail 列版本 + 约束预判 ----
        & $exe pkg registry $reg | Out-Null
        $outB = & $exe pkg avail webkittest 2>&1 | Out-String
        $codeB = $LASTEXITCODE
        Assert-True "B avail         列三版本、按 >=1.2.0 会装 2.0.0" `
            ($codeB -eq 0 -and $outB.Contains("1.0.0 1.2.0 2.0.0") -and $outB.Contains("会装 2.0.0")) $outB

        # ---- 远程：python 起静态源 ----
        $pyCmd = Get-Command python -ErrorAction SilentlyContinue
        if (-not $pyCmd) {
            $skip += 4
            Write-Host "  [SKIP] C/D/E/F 没有 python，跳过远程用例"
        }
        else {
            $lport = 8101 + (Get-Random -Maximum 400)
            $srv = Start-Process -FilePath $pyCmd.Source -ArgumentList "-m", "http.server", "$lport", "--bind", "127.0.0.1", "--directory", $reg -PassThru -WindowStyle Hidden
            $up = $false
            for ($i = 0; $i -lt 20; $i++) {
                Start-Sleep -Milliseconds 250
                try { $r = Invoke-WebRequest "http://127.0.0.1:$lport/index.txt" -UseBasicParsing -TimeoutSec 2; if ($r.StatusCode -eq 200) { $up = $true; break } } catch { }
            }
            if (-not $up) {
                $skip += 4
                Write-Host "  [SKIP] C/D/E/F 本地 http 源没起来（端口 $lport）"
            }
            else {
                & $exe pkg registry "http://127.0.0.1:$lport" | Out-Null
                Remove-Item -LiteralPath (Join-Path $proj "lib\webkittest") -Recurse -Force -ErrorAction SilentlyContinue
                Write-Toml ">=1.0.0"

                # C 远端有索引：按命令行约束挑版本 + sha 校验
                Assert-Run "C 远端索引装包   @==1.0.0 -> 1.0.0，sha 一致" 0 "1.0.0" @("索引选 webkittest 1.0.0", "sha256 与索引一致") @("pkg", "install", "webkittest@==1.0.0")

                # D 远端 zip 被改过：sha 拦下
                $zip2 = Join-Path $reg "webkittest\webkittest-2.0.0.zip"
                Copy-Item $zip2 "$zip2.orig" -Force
                $fs = [System.IO.File]::Open($zip2, 'Append', 'Write'); $fs.WriteByte(0x20); $fs.Close()
                try {
                    Assert-Run "D 篡改被拦       sha256 不符，退出 1" 1 "" @("下载内容与索引 sha256 不符") @("pkg", "install", "webkittest@==2.0.0")
                }
                finally { Move-Item "$zip2.orig" $zip2 -Force }

                # E 远端没有索引：回退单版本路径，404 要报"取不到"而不是"tar 解包失败"
                Remove-Item -LiteralPath (Join-Path $reg "index.txt") -Force -ErrorAction SilentlyContinue
                Assert-Run "E 无索引回退     404 报取不到，不报解包失败" 1 "" @("远端无索引", "取不到") @("pkg", "install", "webkittest")
            }
        }

        # ---- F check --no-hash ----
        $outF = & $exe pkg check --no-hash 2>&1 | Out-String
        $codeF = $LASTEXITCODE
        Assert-True "F check --no-hash 退出 0，明示跳过指纹" ($codeF -eq 0 -and $outF.Contains("跳过（--no-hash")) $outF

        # ---- G 读 Python 侧 index.json（官方源格式：平铺 zip + index.json）----
        $jsonSrc = Join-Path $root "dist\registry"
        if (-not (Test-Path (Join-Path $jsonSrc "index.json"))) {
            $skip += 1
            Write-Host "  [SKIP] G 没有 dist\registry\index.json，跳过"
        }
        else {
            $jc = Path-UnderTmp (Join-Path $tmpRoot "idxjson_$tag")
            Copy-Item $jsonSrc $jc -Recurse -Force
            Remove-Item -LiteralPath (Join-Path $jc "index.txt") -Force -ErrorAction SilentlyContinue
            & $exe pkg registry $jc | Out-Null
            Remove-Item -LiteralPath (Join-Path $proj "lib\webkittest") -Recurse -Force -ErrorAction SilentlyContinue
            Write-Toml ">=0.1.0"
            $outG = & $exe pkg avail datex 2>&1 | Out-String
            $g1 = ($LASTEXITCODE -eq 0 -and $outG.Contains("datex 可用版本：0.1.0"))
            $outG2 = & $exe pkg install "datex@>=0.1.0" 2>&1 | Out-String
            $g2 = ($LASTEXITCODE -eq 0 -and $outG2.Contains("从本地 registry 取 datex 0.1.0") -and (Test-Path (Join-Path $proj "lib\datex\impor.toml")))
            Assert-True "G 读 index.json    avail 认 0.1.0、装 datex 成功" ($g1 -and $g2) ($outG + $outG2)
        }
    }
    finally { Pop-Location }
}
finally {
    if ($srv) { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue }
    if ($hadReg) { Copy-Item $regBak $regFile -Force }
    else { Remove-Item -LiteralPath $regFile -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $regBak -Force -ErrorAction SilentlyContinue
    foreach ($p in @($reg, $proj)) {
        if ($p.StartsWith($tmpRoot + '\')) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    }
    $arts = Join-Path $root ".impor\artifacts"
    if (Test-Path $arts) {
        Get-ChildItem -LiteralPath $arts -Filter "webkittest-*.zip" -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ""
if ($skip -gt 0) { Write-Host "结果：$pass 通过 / $fail 失败 / $skip 跳过" }
else { Write-Host "结果：$pass 通过 / $fail 失败" }
if ($fail -gt 0) { exit 1 }
exit 0
