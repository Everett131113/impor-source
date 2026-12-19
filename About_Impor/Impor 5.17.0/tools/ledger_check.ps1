# ledger_check.ps1 —— 核自举代际账本（时间序列证据的守门人）
#
# 为什么要有这个脚本：账本这东西的价值全在"没人能偷偷改"。
# 一份 hand-written 的 JSON 谁都能编辑，所以每次都要机器核三件事：
#   ① 账本最后一条是不是当前 impor\imporc.exe 的真实哈希（头对齐）
#   ② 上一代条目是不是 bootstrap\imporc_prev.exe 的真实哈希（能退回去）
#   ③ 和 git 里的上一版比，旧条目有没有被改写（只追加）
# 外加结构检查：代次严格递增、全量哈希不重复、日期不倒流、
# verify_bootstrap.ps1 里那个 $expectedFixedPoint 与账本头一致。
#
# 用法：
#   pwsh -File tools\ledger_check.ps1
#   pwsh -File tools\ledger_check.ps1 -Ledger docs\release-ledger.json -NoGit
#
# 退出码：0 通过；1 不通过（每条失败都打印具体哪个字段对不上）

param(
    [string]$RepoRoot = '',
    [string]$Ledger = 'docs\release-ledger.json',
    [switch]$NoGit
)

$ErrorActionPreference = 'Stop'
if (-not $RepoRoot) { $RepoRoot = Split-Path -Parent $PSScriptRoot }
$repo = (Resolve-Path -LiteralPath $RepoRoot).Path
$ledgerPath = if ([IO.Path]::IsPathRooted($Ledger)) { $Ledger } else { Join-Path $repo $Ledger }

function Short([string]$h) { if ($h -and $h.Length -ge 16) { return $h.Substring(0,8) + '…' + $h.Substring($h.Length-8) } return $h }
function Get-Sha([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

$fail = @()
function Bad($msg) { $script:fail += $msg; Write-Host ("  [x] " + $msg) -ForegroundColor Red }
function Ok($msg)  { Write-Host ("  [v] " + $msg) -ForegroundColor Green }

Write-Host "== 账本 =="
if (-not (Test-Path -LiteralPath $ledgerPath)) { Write-Host "  缺少账本：$ledgerPath"; exit 1 }
$raw = Get-Content -LiteralPath $ledgerPath -Raw -Encoding utf8
$L = $raw | ConvertFrom-Json
Write-Host ("  文件   {0}" -f $ledgerPath.Substring($repo.Length + 1))
Write-Host ("  条目   {0} 代" -f @($L.generations).Count)
Write-Host ("  账本哈希 {0}" -f (Get-Sha $ledgerPath))

# ---- 1. 结构 ----
Write-Host ""
Write-Host "== 结构 =="
if ($L.schema -ne 1) { Bad "schema 应为 1，实际 $($L.schema)" }

$gens = @($L.generations)
if ($gens.Count -eq 0) { Bad "账本没有任何代次" }
$prev = 0
foreach ($g in $gens) {
    if ($null -eq $g.gen) { Bad "有条目缺 gen 字段"; continue }
    if ($g.gen -le $prev) { Bad "代次没有严格递增：$prev → $($g.gen)" }
    $prev = $g.gen
    if (-not $g.fixed_point_prefix) { Bad "第 $($g.gen) 代缺 fixed_point_prefix" }
    if ($g.fixed_point) {
        if ($g.fixed_point -notmatch '^[0-9A-F]{64}$') { Bad "第 $($g.gen) 代 fixed_point 不是 64 位大写十六进制" }
        if (-not $g.bytes) { Bad "第 $($g.gen) 代有全量哈希却没有字节数" }
    } else {
        if ($g.fixed_point_prefix -match '^[0-9A-F]{64}$') { Bad "第 $($g.gen) 代 fixed_point 为空但 prefix 是全长，字段用错" }
    }
    if (-not $g.trigger) { Bad "第 $($g.gen) 代缺 trigger（这一代为什么动）" }
    if (-not $g.source)  { Bad "第 $($g.gen) 代缺 source（数字出自哪份文档）" }
}
if ($fail.Count -eq 0) { Ok "字段齐全，代次严格递增" }

$fulls = @($gens | Where-Object { $_.fixed_point } | ForEach-Object { $_.fixed_point })
$dup = @($fulls | Group-Object | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name })
if ($dup.Count -gt 0) { Bad ("全量哈希重复：" + ($dup -join ', ')) }

$dated = @($gens | Where-Object { $_.date } | Sort-Object gen)
for ($i = 1; $i -lt $dated.Count; $i++) {
    if ([string]$dated[$i].date -lt [string]$dated[$i-1].date) {
        Bad "日期倒流：第 $($dated[$i-1].gen) 代 $($dated[$i-1].date) → 第 $($dated[$i].gen) 代 $($dated[$i].date)"
    }
}
if ($fail.Count -eq 0) { Ok "哈希无重复，日期不倒流" }

# ---- 2. 头对齐当前种子 ----
Write-Host ""
Write-Host "== 与真实文件对齐 =="
$head = $gens[-1]
$seed = Join-Path $repo 'impor\imporc.exe'
$prevSeed = Join-Path $repo 'bootstrap\imporc_prev.exe'

$h = Get-Sha $seed
if (-not $h) {
    Bad "找不到种子编译器 impor\imporc.exe"
} elseif (-not $head.fixed_point) {
    Bad "账本最后一条没有全量哈希，无法核头"
} else {
    Write-Host ("  当前种子 {0:N0} 字节  {1}" -f (Get-Item -LiteralPath $seed).Length, $h)
    if ($h -ne $head.fixed_point) { Bad "种子哈希与账本头不一致（账本 $(Short $head.fixed_point)，实际 $(Short $h)）——换种子后要在账本追加一代，不能改旧条目" }
    elseif ((Get-Item -LiteralPath $seed).Length -ne $head.bytes) { Bad "种子字节数 $((Get-Item -LiteralPath $seed).Length) 与账本 $($head.bytes) 不一致" }
    else { Ok "账本头 == 当前种子（第 $($head.gen) 代）" }
}

if (Test-Path -LiteralPath $prevSeed) {
    $hp = Get-Sha $prevSeed
    Write-Host ("  prev    {0:N0} 字节  {1}" -f (Get-Item -LiteralPath $prevSeed).Length, $hp)
    $prevEntry = @($gens | Where-Object { $_.fixed_point -and $_.fixed_point -eq $hp })
    if ($prevEntry.Count -eq 0) {
        Bad "bootstrap\imporc_prev.exe 的哈希不在账本里——回滚目标必须是账本记录过的某一代"
    } else {
        Ok "回滚目标 = 账本第 $($prevEntry[0].gen) 代"
    }
} else {
    Write-Host "  （没有 bootstrap\imporc_prev.exe，跳过回滚目标检查）"
}

# ---- 3. verify_bootstrap.ps1 里的常量不能和账本各说各话 ----
$vb = Join-Path $repo 'tools\verify_bootstrap.ps1'
if (Test-Path -LiteralPath $vb) {
    $m = [regex]::Match((Get-Content -LiteralPath $vb -Raw), '\$expectedFixedPoint\s*=\s*"([0-9A-F]{64})"')
    if (-not $m.Success) {
        Bad "verify_bootstrap.ps1 里找不到 \$expectedFixedPoint"
    } elseif ($head.fixed_point -and $m.Groups[1].Value -ne $head.fixed_point) {
        Bad "verify_bootstrap.ps1 的 expectedFixedPoint 与账本头不一致（脚本 $(Short $m.Groups[1].Value)，账本 $(Short $head.fixed_point)）"
    } else {
        Ok "verify_bootstrap.ps1 的 expectedFixedPoint == 账本头"
    }
} else {
    Bad "缺少 tools\verify_bootstrap.ps1"
}

# ---- 4. 只追加：和 git 里的上一版比 ----
Write-Host ""
Write-Host "== 只追加（对 git HEAD 里那一版） =="
if ($NoGit) {
    Write-Host "  （-NoGit，跳过）"
} else {
    $rel = $ledgerPath.Substring($repo.Length + 1) -replace '\\', '/'
    $old = $null
    Push-Location -LiteralPath $repo
    try { $old = (& git show ("HEAD:" + $rel) 2>$null | Out-String) } finally { Pop-Location }
    if (-not $old -or $old.Trim() -eq '') {
        Write-Host "  （HEAD 里还没有这份账本，本次入库即首版）"
    } else {
        try { $oldL = $old | ConvertFrom-Json } catch { $oldL = $null }
        if (-not $oldL) {
            Write-Host "  （HEAD 版本解析失败，跳过）"
        } else {
            $oldGens = @($oldL.generations)
            $cut = 0
            for ($i = 0; $i -lt $oldGens.Count; $i++) {
                $a = $oldGens[$i]; $b = $gens[$i]
                if ($null -eq $b) { break }
                if ($a.gen -ne $b.gen) { break }
                if ($a.fixed_point -ne $b.fixed_point) { break }
                if ($a.bytes -ne $b.bytes) { break }
                if ($a.date -ne $b.date) { break }
                $cut = $i + 1
            }
            if ($cut -lt $oldGens.Count) {
                Bad "旧条目被改写了：HEAD 有 $($oldGens.Count) 代，前 $cut 代能对上，第 $($cut+1) 代（gen=$($oldGens[$cut].gen)）对不上——账本只许追加"
            } else {
                Ok ("HEAD 的 $($oldGens.Count) 代全部原样保留，本次新增 {0} 代" -f ($gens.Count - $oldGens.Count))
            }
        }
    }
}

# ---- 收尾 ----
Write-Host ""
if ($fail.Count -gt 0) {
    Write-Host ("判定：不通过（{0} 处）" -f $fail.Count) -ForegroundColor Red
    exit 1
}
$headShort = Short $head.fixed_point
Write-Host ("判定：通过 —— 账本头 = 第 {0} 代 {1}，{2:N0} 字节，{3} 条全部可核" -f $head.gen, $headShort, $head.bytes, $gens.Count) -ForegroundColor Green
exit 0
