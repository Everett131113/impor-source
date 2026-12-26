# pkg run / [dev-dependencies] 自检：脚本与开发依赖
#
# 用法（在任意目录）：
#   pwsh -File tools\pkg_run_selftest.ps1
#
# 做法：在 %TEMP% 造一个本地源（含 dl 1.0.0）、一个带 [scripts] 与
# [dev-dependencies] 的工程，验证：
#   列脚本 / 跑脚本 / 退出码透传 / 额外参数透传 / 三种错误路径 /
#   dev 依赖「装前报错 → install 连带装 → 装后通过」。
# 结束前还原 registry、删临时目录。全程不联网。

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
$reg = Path-UnderTmp (Join-Path $tmpRoot "runreg_$tag")
$proj = Path-UnderTmp (Join-Path $tmpRoot "runproj_$tag")
$src = Path-UnderTmp (Join-Path $tmpRoot "runsrc_$tag")
$bare = Path-UnderTmp (Join-Path $tmpRoot "runbare_$tag")
$regFile = Join-Path $root ".impor\registry.txt"
$regBak = Join-Path $tmpRoot "runregbak_$tag.txt"
$hadReg = Test-Path $regFile

$pass = 0
$fail = 0
function Assert-True($name, $cond, $detail) {
    if ($cond) { $script:pass++; Write-Host "  [OK]   $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name"; if ($detail) { Write-Host ($detail -replace "(?m)^", "         ") } }
}

$tomlFull = @'
name = "runproj"
version = "0.1.0"
entry = "main.impor"

[dev-dependencies]
dl = ">=1.0.0"

[scripts]
hi = "echo run-ok"
fail7 = "cmd /c exit 7"
args = "echo got"
prehook = "echo PRE"
hook = "echo BODY"
posthook = "echo POST"
solo = "cmd /c exit 6"
postsolo = "echo SHOULD-NOT-RUN"
preblock = "cmd /c exit 5"
block = "echo NEVER"
'@

try {
    Write-Host "pkg run 自检（$root）"
    New-Item -ItemType Directory -Force -Path $reg, (Join-Path $reg "dl"), (Join-Path $src "dl"), $proj, $bare | Out-Null
    if ($hadReg) { Copy-Item $regFile $regBak -Force }

    # 造一个 dev 依赖包 dl 1.0.0，压进本地源
    Set-Content -Path (Join-Path $src "dl\impor.toml") -Value "name = `"dl`"`nversion = `"1.0.0`"`n" -Encoding ascii
    Set-Content -Path (Join-Path $src "dl\dl.impor") -Value "def dl()`n    return 0`n" -Encoding ascii
    Compress-Archive -Path (Join-Path $src "dl\*") -DestinationPath (Join-Path $reg "dl\dl-1.0.0.zip") -Force
    & $exe pkg registry $reg | Out-Null

    Set-Content -Path (Join-Path $proj "impor.toml") -Value $tomlFull -Encoding ascii

    Push-Location $proj
    try {
        # ---- A 列脚本 ----
        $outA = & $exe pkg run 2>&1 | Out-String
        $codeA = $LASTEXITCODE
        Assert-True "A 列脚本        含 hi 与命令原文" `
            ($codeA -eq 0 -and $outA.Contains("共 10 条") -and $outA.Contains("hi") -and $outA.Contains("echo run-ok")) $outA

        # ---- B 跑脚本 ----
        $outB = & $exe pkg run hi 2>&1 | Out-String
        Assert-True "B 跑脚本        退出 0，输出 run-ok" ($LASTEXITCODE -eq 0 -and $outB.Contains("run-ok")) $outB

        # ---- C 退出码透传 ----
        $outC = & $exe pkg run fail7 2>&1 | Out-String
        $codeC = $LASTEXITCODE
        Assert-True "C 退出码透传    脚本退出 7 -> impor 退出 7" ($codeC -eq 7 -and $outC.Contains("退出码 7")) ($outC + "`nrc=$codeC")

        # ---- D 额外参数透传 ----
        $outD = & $exe pkg run args a1 a2 2>&1 | Out-String
        Assert-True "D 参数透传      got a1 a2" ($LASTEXITCODE -eq 0 -and $outD.Contains("got a1 a2")) $outD

        # ---- G 不认识的脚本 ----
        $outG = & $exe pkg run nope 2>&1 | Out-String
        Assert-True "G 未知脚本      退出 1，列出可用脚本" `
            ($LASTEXITCODE -eq 1 -and $outG.Contains("没有脚本 nope") -and $outG.Contains("hi")) $outG

        # ---- J pre/post 钩子顺序 ----
        $outJ = & $exe pkg run hook 2>&1 | Out-String
        $iPre = $outJ.IndexOf("PRE")
        $iBody = $outJ.IndexOf("BODY")
        $iPost = $outJ.IndexOf("POST")
        Assert-True "J 钩子顺序      PRE -> BODY -> POST" `
            ($LASTEXITCODE -eq 0 -and $iPre -ge 0 -and $iBody -gt $iPre -and $iPost -gt $iBody) $outJ

        # ---- K 本体失败：post 不跑 ----
        $outK = & $exe pkg run solo 2>&1 | Out-String
        $codeK = $LASTEXITCODE
        Assert-True "K 失败不跑 post 退出码 6，post 没执行" `
            ($codeK -eq 6 -and -not $outK.Contains("SHOULD-NOT-RUN")) ($outK + "`nrc=$codeK")

        # ---- L pre 失败：本体不跑 ----
        $outL = & $exe pkg run block 2>&1 | Out-String
        $codeL = $LASTEXITCODE
        Assert-True "L pre 挡住本体  退出码 5，本体没执行" `
            ($codeL -eq 5 -and -not $outL.Contains("NEVER") -and $outL.Contains("没跑")) ($outL + "`nrc=$codeL")

        # ---- H dev 依赖三步 ----
        $h1 = & $exe pkg check 2>&1 | Out-String
        $c1 = $LASTEXITCODE
        $h2 = & $exe pkg install 2>&1 | Out-String
        $c2 = $LASTEXITCODE
        $h3 = & $exe pkg check 2>&1 | Out-String
        $c3 = $LASTEXITCODE
        $installed = Test-Path (Join-Path $proj "lib\dl\impor.toml")
        Assert-True "H dev 依赖      装前 x(dev) 失败 -> install 连带装 -> check 通过" `
            ($c1 -eq 1 -and $h1.Contains("(dev)") -and $c2 -eq 0 -and $installed -and $c3 -eq 0 -and $h3.Contains("开发依赖 1 条在位")) `
            ($h1 + $h2 + $h3)
    }
    finally { Pop-Location }

    # ---- E 没有 [scripts] 段 ----
    $noScripts = "name = `"bare`"`nversion = `"0.1.0`"`n`n[module_search_paths]`npaths = [`".`"]`n"
    Set-Content -Path (Join-Path $proj "impor.toml") -Value $noScripts -Encoding ascii
    Push-Location $proj
    try {
        $outE = & $exe pkg run hi 2>&1 | Out-String
        Assert-True "E 无 scripts 段  退出 1，给出写法提示" `
            ($LASTEXITCODE -eq 1 -and $outE.Contains("没有 [scripts] 段")) $outE
    }
    finally { Pop-Location }

    # ---- F 没有 impor.toml ----
    Push-Location $bare
    try {
        $outF = & $exe pkg run hi 2>&1 | Out-String
        Assert-True "F 无 toml        退出 1，提示要 impor.toml" `
            ($LASTEXITCODE -eq 1 -and $outF.Contains("没有 impor.toml")) $outF
    }
    finally { Pop-Location }
}
finally {
    if ($hadReg) { Copy-Item $regBak $regFile -Force }
    else { Remove-Item -LiteralPath $regFile -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $regBak -Force -ErrorAction SilentlyContinue
    foreach ($p in @($reg, $proj, $src, $bare)) {
        if ($p.StartsWith($tmpRoot + '\')) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    }
    $arts = Join-Path $root ".impor\artifacts"
    if (Test-Path $arts) {
        Get-ChildItem -LiteralPath $arts -Filter "dl-*.zip" -ErrorAction SilentlyContinue |
            ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }
    }
}

Write-Host ""
Write-Host "结果：$pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 }
exit 0
