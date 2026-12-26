# tools\check-versions.ps1 —— 版本同源校验（5.18.0 Beta 门槛 G7）
#
# 唯一真源：项目根 VERSION（PEP 440 形式，如 5.18.0-alpha）。
# 其他任何地方写的版本号都必须与它同底（5.18.0）；只有"历史发行包"允许不同，
# 且必须落在 -HistoricalAllow 白名单里，不能靠"我记着它是故意的"来放行。
#
#   usage:  check-versions.ps1            只校验，不一致退出码 1
#           check-versions.ps1 -Fix       把能安全推导的地方（lsp serverInfo）改成真源值
#           check-versions.ps1 -Deep      额外跑 imporc.exe version 与 python -m impor version
#
#   接入：  tools\gates.ps1、.github\workflows\gates.yml

param(
    [switch]$Fix,
    [switch]$Deep,
    # 允许保留旧版号的历史发行包（相对项目根的路径片段）
    [string[]]$HistoricalAllow = @('dist\Impor-5.17-clean-x64')
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bad = 0
$warn = 0

function Say($state, $item, $value, $note) {
    $mark = switch ($state) { 'ok' { '  ok  ' } 'fail' { ' FAIL ' } 'hist' { ' hist ' } 'warn' { ' WARN ' } }
    Write-Host ("{0} {1,-26} {2,-16} {3}" -f $mark, $item, $value, $note)
}

$versionFile = Join-Path $root 'VERSION'
if (-not (Test-Path -LiteralPath $versionFile)) {
    Write-Host "找不到 $versionFile —— 这个仓库不是 Impor 主体？"
    exit 2
}
$expected = (Get-Content -LiteralPath $versionFile -Raw).Trim()
if ($expected -notmatch '^\d+\.\d+\.\d+(-[0-9A-Za-z][0-9A-Za-z.\-]*)?$') {
    Say 'fail' 'VERSION' $expected '不是 PEP 440 形式（不能带空格，用 5.18.0-alpha 这种）'
    exit 1
}
$base = ($expected -split '-')[0]
Write-Host "真源 VERSION = $expected   （同底判据：$base）"
Write-Host ""

# ---- 1. impor\VERSION ----
$p = Join-Path $root 'impor\VERSION'
if (Test-Path -LiteralPath $p) {
    $v = (Get-Content -LiteralPath $p -Raw).Trim()
    if ($v -eq $expected) { Say 'ok' 'impor\VERSION' $v '' }
    else { Say 'fail' 'impor\VERSION' $v "应为 $expected"; $bad++ }
} else { Say 'fail' 'impor\VERSION' '(缺失)' '应存在'; $bad++ }

# ---- 2. impor\version.py 的 _BASE ----
$p = Join-Path $root 'impor\version.py'
if (Test-Path -LiteralPath $p) {
    $txt = Get-Content -LiteralPath $p -Raw
    $m = [regex]::Match($txt, '_BASE\s*=\s*"([^"]*)"')
    if (-not $m.Success) { Say 'fail' 'version.py _BASE' '(未找到)' '解析不到 _BASE'; $bad++ }
    elseif ($m.Groups[1].Value -eq $expected) { Say 'ok' 'version.py _BASE' $m.Groups[1].Value '' }
    else { Say 'fail' 'version.py _BASE' $m.Groups[1].Value "应为 $expected"; $bad++ }
} else { Say 'fail' 'version.py' '(缺失)' '应存在'; $bad++ }

# ---- 3. site\update.json ----
$p = Join-Path $root 'site\update.json'
if (Test-Path -LiteralPath $p) {
    $u = Get-Content -LiteralPath $p -Raw | ConvertFrom-Json
    if ($u.version -eq $expected) { Say 'ok' 'update.json version' $u.version '' }
    else { Say 'fail' 'update.json version' $u.version "应为 $expected"; $bad++ }
    if ([string]::IsNullOrWhiteSpace($u.url) -or [string]::IsNullOrWhiteSpace($u.sha256)) {
        if ($u.published -eq $false) {
            Say 'ok' 'update.json 发布状态' 'published=false' '显式未发布，客户端提示"尚未发布"而非报错'
        } else {
            Say 'warn' 'update.json url/sha256' '(空)' 'published 为真却没有 url：旧版点检查更新会失败'
            $warn++
        }
    } else { Say 'ok' 'update.json url/sha256' '已填' '' }
    # 5.18：update.json 里登记的命令行包哈希，必须等于 dist 里真实那个 zip
    if ($u.exe -and $u.exe.sha256) {
        $zipPath = Join-Path $root ("dist\" + $u.exe.name)
        if (Test-Path -LiteralPath $zipPath) {
            $real = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash
            if ($real -eq $u.exe.sha256.ToUpper()) { Say 'ok' 'update.json exe.sha256' '与 dist 一致' '' }
            else { Say 'fail' 'update.json exe.sha256' $u.exe.sha256 '与 dist 里的 zip 不一致'; $bad++ }
        } else {
            Say 'warn' 'update.json exe 包' $u.exe.name 'dist 里还没有这个 zip（先跑 make_dist）'
            $warn++
        }
    }
} else { Say 'fail' 'site\update.json' '(缺失)' '应存在'; $bad++ }

# ---- 4. pyproject.toml 必须动态读 VERSION ----
$p = Join-Path $root 'pyproject.toml'
if (Test-Path -LiteralPath $p) {
    $txt = Get-Content -LiteralPath $p -Raw
    if ($txt -match 'version\s*=\s*\{\s*file\s*=\s*\[\s*"VERSION"\s*\]\s*\}') {
        Say 'ok' 'pyproject version' '读 VERSION' ''
    } else {
        Say 'fail' 'pyproject version' '不是动态读 VERSION' '打包会与 VERSION 脱钩'; $bad++
    }
} else { Say 'fail' 'pyproject.toml' '(缺失)' '应存在'; $bad++ }

# ---- 5. launcher\impor_lsp.impor 的 serverInfo ----
$p = Join-Path $root 'launcher\impor_lsp.impor'
if (Test-Path -LiteralPath $p) {
    $lines = Get-Content -LiteralPath $p
    $idx = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match 'serverInfo') { $idx = $i; break } }
    if ($idx -lt 0) { Say 'warn' 'lsp serverInfo' '(未找到)' '源头里没有 serverInfo，跳过'; $warn++ }
    else {
        $m = [regex]::Match($lines[$idx], '\d+\.\d+\.\d+(?:-[A-Za-z0-9.]+)?')
        $cur = if ($m.Success) { $m.Value } else { '(未解析)' }
        if ($cur -eq $expected) { Say 'ok' 'lsp serverInfo' $cur '' }
        elseif ($Fix) {
            $lines[$idx] = $lines[$idx].Remove($m.Index, $m.Length).Insert($m.Index, $expected)
            Set-Content -LiteralPath $p -Value $lines -Encoding utf8
            Say 'ok' 'lsp serverInfo' "$cur -> $expected" '已按 -Fix 改写源文件（exe 需重编）'
        }
        else { Say 'fail' 'lsp serverInfo' $cur "应为 $expected（-Fix 可改源）"; $bad++ }
        # 源比 exe 新 = exe 里还是旧版号
        # 判据取真正被编进 exe 的那份源：launcher\impor_lsp.exe 由
        # imporc_core\build_lsp.ps1 链接 tools\impor_lsp.c + C 核心生成，
        # launcher\impor_lsp.impor 是另一套（未被这个 exe 使用）。
        $exe = Join-Path $root 'launcher\impor_lsp.exe'
        if (Test-Path -LiteralPath $exe) {
            $srcs = @($p, (Join-Path $root 'tools\impor_lsp.c')) | Where-Object { Test-Path -LiteralPath $_ }
            $newest = ($srcs | ForEach-Object { (Get-Item -LiteralPath $_).LastWriteTime } | Measure-Object -Maximum).Maximum
            if ($newest -gt (Get-Item -LiteralPath $exe).LastWriteTime) {
                Say 'warn' 'lsp.exe 需重编' '源比 exe 新' '二进制里的版号还是旧的（pwsh imporc_core\build_lsp.ps1）'
                $warn++
            }
        }
    }
} else { Say 'warn' 'launcher\impor_lsp.impor' '(缺失)' '跳过'; $warn++ }

# ---- 5b. tools\impor_lsp.c 的 serverInfo（这才是 launcher\impor_lsp.exe 里的版号） ----
$lspC = Join-Path $root 'tools\impor_lsp.c'
if (Test-Path -LiteralPath $lspC) {
    $lines = Get-Content -LiteralPath $lspC
    $idx = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match 'impor-lsp') { $idx = $i; break } }
    if ($idx -lt 0) { Say 'warn' 'lsp.c serverInfo' '(未找到)' '源头里没有 impor-lsp 版号串，跳过'; $warn++ }
    else {
        $m = [regex]::Match($lines[$idx], '\d+\.\d+\.\d+(?:-[A-Za-z0-9.]+)?')
        $cur = if ($m.Success) { $m.Value } else { '(未解析)' }
        if ($cur -eq $expected) { Say 'ok' 'lsp.c serverInfo' $cur '' }
        elseif ($Fix) {
            $lines[$idx] = $lines[$idx].Remove($m.Index, $m.Length).Insert($m.Index, $expected)
            Set-Content -LiteralPath $lspC -Value $lines -Encoding utf8
            Say 'ok' 'lsp.c serverInfo' "$cur -> $expected" '已按 -Fix 改写 C 源（exe 需重编）'
        }
        else { Say 'fail' 'lsp.c serverInfo' $cur "应为 $expected（-Fix 可改源）"; $bad++ }
    }
} else { Say 'warn' 'tools\impor_lsp.c' '(缺失)' '跳过'; $warn++ }

# ---- 6. dist 下的发行包 VERSION ----
$distRoot = Join-Path $root 'dist'
if (Test-Path -LiteralPath $distRoot) {
    $any = $false
    Get-ChildItem -LiteralPath $distRoot -Filter 'VERSION' -Recurse -ErrorAction SilentlyContinue | ForEach-Object {
        $any = $true
        $v = (Get-Content -LiteralPath $_.FullName -Raw).Trim()
        $rel = $_.FullName.Substring($root.Length + 1)
        $hist = $false
        foreach ($a in $HistoricalAllow) { if ($rel -like "$a*") { $hist = $true } }
        if ($v -eq $expected) { Say 'ok' $rel $v '' }
        elseif ($hist) { Say 'hist' $rel $v '历史发行包，白名单允许' }
        else { Say 'fail' $rel $v "应为 $expected"; $bad++ }
    }
    if (-not $any) { Say 'warn' 'dist\*\VERSION' '(无)' '还没有任何发行包（G3 未完成）'; $warn++ }
} else { Say 'warn' 'dist' '(不存在)' '还没有发行包（G3 未完成）'; $warn++ }

# ---- 7. 二进制自报（-Deep） ----
if ($Deep) {
    $imporc = Join-Path $root 'impor\imporc.exe'
    if (Test-Path -LiteralPath $imporc) {
        $out = (& $imporc version 2>&1 | Out-String)
        if ($out -match [regex]::Escape($expected)) { Say 'ok' 'imporc.exe' $expected '' }
        else {
            $m = [regex]::Match($out, '\d+\.\d+\.\d+(?:-[A-Za-z0-9.]+)?')
            Say 'fail' 'imporc.exe' $(if ($m.Success) { $m.Value } else { '(未解析)' }) "应为 $expected（版号写死在 bootstrap\imporc.impor，需重编）"
            $bad++
        }
    }
    Push-Location $root
    try {
        $out = (& python -m impor version 2>&1 | Out-String)
        if ($out -match [regex]::Escape($expected)) { Say 'ok' 'python -m impor' $expected '' }
        else { Say 'fail' 'python -m impor' '(不一致)' $out.Trim().Split("`n")[0]; $bad++ }
    } finally { Pop-Location }
}

Write-Host ""
if ($bad) { Write-Host "版本同源：$bad 处不一致，$warn 处提醒 —— 不合格"; exit 1 }
if ($warn) { Write-Host "版本同源：全部同底（$warn 处提醒，不阻塞）"; exit 0 }
Write-Host "版本同源：全部一致"
exit 0
