# 源发布准备：校验 dist\registry，重建 index.json，列出待推送清单
#
# 用法：
#   pwsh -File tools\publish_registry.ps1                 # 校验 + 重建 index.json + 打印清单
#   pwsh -File tools\publish_registry.ps1 -Check          # 只校验，不写任何文件
#   pwsh -File tools\publish_registry.ps1 -Registry D:\x  # 指定源目录
#
# 为什么要有这一步：`impor pkg` 读索引时 index.txt 优先、index.json 兜底，
# 而 index.json 一直是 Python 侧 pkgmgr 写的格式（indent=2，packages/schema/updated）。
# 原生命令 `pkg index` 只写 txt，于是新发的包在 json 里看不到。
# 这个脚本只做"把两边拉齐"，不碰 zip、不改 txt；推送要人工执行（脚本只打印命令）。
#
# 注意：本脚本是"发布准备工具"，跑在 Windows PowerShell 上，不是 Impor 运行时的一部分。

param(
    [string]$Registry = "",
    [switch]$Check
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent (Split-Path -Parent $PSCommandPath)
if (-not $Registry) { $Registry = Join-Path $root "dist\registry" }
if (-not (Test-Path $Registry)) { Write-Host "[FAIL] 源目录不存在：$Registry"; exit 1 }

$exe = Join-Path $root "impor_native.exe"
$indexTxt = Join-Path $Registry "index.txt"
$indexJson = Join-Path $Registry "index.json"

if (-not (Test-Path $indexTxt)) {
    Write-Host "[FAIL] 没有 index.txt，先跑：impor pkg index `"$Registry`""
    exit 1
}

# ---- 1. 读 index.txt ----
$rows = @()
foreach ($ln in Get-Content $indexTxt) {
    $s = $ln.Trim()
    if ($s -eq "" -or $s.StartsWith("#")) { continue }
    $p = $s.Split("|")
    if ($p.Count -lt 4) { Write-Host "[FAIL] 索引行格式不对：$s"; exit 1 }
    $rows += [pscustomobject]@{
        name = $p[0]; version = $p[1]; sha256 = $p[2]
        url  = $p[3]; deprecated = $(if ($p.Count -ge 5) { $p[4] } else { "" })
    }
}

# ---- 2. 校验每个 zip 存在且 sha 对得上 ----
$bad = 0
$ok = 0
foreach ($r in $rows) {
    $zp = Join-Path $Registry ($r.url -replace "/", "\")
    if (-not (Test-Path $zp)) {
        Write-Host "  [x] 缺文件  $($r.name) $($r.version) -> $($r.url)"
        $bad++; continue
    }
    $h = (Get-FileHash -LiteralPath $zp -Algorithm SHA256).Hash.ToLower()
    if ($r.sha256 -ne "" -and $h -ne $r.sha256.ToLower()) {
        Write-Host "  [x] sha 不符 $($r.name) $($r.version)（索引 $($r.sha256.Substring(0,12))… 实际 $($h.Substring(0,12))…）"
        $bad++; continue
    }
    $ok++
}
Write-Host "索引 $($rows.Count) 行：$ok 个 zip 校验通过，$bad 个有问题"
if ($bad -gt 0) { Write-Host "[FAIL] 先修索引或补文件（重跑 impor pkg index）"; exit 1 }

# 包名/版本重复检查
$dup = $rows | Group-Object { "$($_.name)@$($_.version)" } | Where-Object { $_.Count -gt 1 }
if ($dup) {
    Write-Host "[FAIL] 索引里有重复条目：$(($dup | ForEach-Object { $_.Name }) -join ', ')"
    exit 1
}

if ($Check) {
    # txt 与 json 漂移检查：两个索引说的不是同一批包，装包结果就会因读哪份而不同
    if (Test-Path $indexJson) {
        try {
            # -AsHashtable 很关键：默认返回 PSCustomObject，用 $obj.$name 这种动态访问
            # 在含点号的键（"0.1.0"）上会静默失败（取到 $null），于是脚本以为老条目没有
            # description，重建时把元数据全抹成空串。用 Hashtable 的下标访问才可靠。
            $jj = Get-Content $indexJson -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable
            $txtSet = @{}
            foreach ($r in $rows) { $txtSet["$($r.name)@$($r.version)"] = $true }
            $jsonSet = @{}
            foreach ($nm in $jj["packages"].Keys) {
                foreach ($v in $jj["packages"][$nm].Keys) { $jsonSet["$nm@$v"] = $true }
            }
            $onlyTxt = $txtSet.Keys | Where-Object { -not $jsonSet.ContainsKey($_) }
            $onlyJson = $jsonSet.Keys | Where-Object { -not $txtSet.ContainsKey($_) }
            if ($onlyTxt -or $onlyJson) {
                if ($onlyTxt) { Write-Host "  [漂移] 只在 txt 里有：$($onlyTxt -join ', ')" }
                if ($onlyJson) { Write-Host "  [漂移] 只在 json 里有：$($onlyJson -join ', ')" }
                Write-Host "[WARN] 两份索引不一致，跑一次不带 -Check 的本脚本即可拉齐"
                exit 2
            }
            Write-Host "txt 与 json 一致（各 $($txtSet.Count) 个 包@版本）"
        } catch {
            Write-Host "[WARN] index.json 解析失败（$($_.Exception.Message)），跳过一致性检查"
        }
    }
    Write-Host "[OK] 校验通过（-Check 模式，未改任何文件）"
    exit 0
}

# ---- 3. 重建 index.json（保留已有条目的元数据，只为缺失的补块） ----
$old = $null
if (Test-Path $indexJson) {
    try {
        # -AsHashtable：既保留 ISO 时间戳字符串原样（不会变成 "12/19/2026 05:12:26"），
        # 又让嵌套的 "0.1.0" 这种键能可靠访问。
        $old = Get-Content $indexJson -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable
    } catch { $old = $null }
}

# 把任何形式的旧时间戳统一成 ISO 8601（带 Z）
function Normalize-Iso($v) {
    if ([string]::IsNullOrWhiteSpace($v)) { return (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ") }
    $s = [string]$v
    if ($s -match '^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z?$') {
        if ($s.EndsWith("Z")) { return $s }
        return $s + "Z"
    }
    try {
        return ([DateTime]::Parse($s, [Globalization.CultureInfo]::InvariantCulture)).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    } catch {
        return (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    }
}

function Get-OldEntry($nm, $ver) {
    if ($null -eq $old) { return $null }
    if (-not $old.ContainsKey("packages")) { return $null }
    $pk = $old["packages"]
    if (-not $pk.ContainsKey($nm)) { return $null }
    $versions = $pk[$nm]
    if (-not $versions.ContainsKey($ver)) { return $null }
    return $versions[$ver]
}

# 描述兜底表：老条目没有 description 时用这里补（重启发布不改历史 sha，只补文字）
$descTable = @{
    webkit   = "HTML 转义与标签组装：转义文本、编码属性、拼装元素"
    filekit  = "文件与路径：读写、扩展名、路径拼接、目录枚举"
    argkit   = "命令行参数解析：旗标、位置参数、默认值回退"
    demo_pkg = "演示包：最小可装结构示例"
}

# 版本排序：每段左补零到 6 位再按字符串排（1.0.0 < 10.0.0 这样才对）
function Sort-VerKeys($keys) {
    if ($keys.Count -le 1) { return @($keys) }
    return @($keys | Sort-Object { (($_.Split(".") | ForEach-Object { $_.PadLeft(6, "0") }) -join ".") })
}

$packages = [ordered]@{}
$names = $rows | Select-Object -ExpandProperty name -Unique | Sort-Object
$added = 0
$kept = 0
foreach ($nm in $names) {
    $vers = [ordered]@{}
    $versOfPkg = @($rows | Where-Object { $_.name -eq $nm })
    $verKeys = $versOfPkg | Select-Object -ExpandProperty version -Unique
    $sorted = Sort-VerKeys $verKeys

    foreach ($v in $sorted) {
        $r = $versOfPkg | Where-Object { $_.version -eq $v } | Select-Object -First 1
        $e = Get-OldEntry $nm $v
        if ($null -ne $e) {
            $desc = ""
            if ($e.ContainsKey("description") -and $e["description"]) { $desc = [string]$e["description"] }
            elseif ($descTable.ContainsKey($nm)) { $desc = $descTable[$nm] }
            $vers[$v] = [ordered]@{
                description = $desc
                published   = (Normalize-Iso $(if ($e.ContainsKey("published")) { $e["published"] } else { "" }))
                requires    = @($(if ($e.ContainsKey("requires") -and $e["requires"]) { $e["requires"] } else { @() }))
                sha256      = $r.sha256
                tags        = @($(if ($e.ContainsKey("tags") -and $e["tags"]) { $e["tags"] } else { @() }))
                url         = $r.url
                yanked      = [bool]$(if ($e.ContainsKey("yanked")) { $e["yanked"] } else { $false })
            }
            $kept++
        } else {
            # 新条目：description 从包自己的 impor.toml 读（没有就空）
            $desc = ""
            $libToml = Join-Path $root "lib\$nm\impor.toml"
            if (Test-Path $libToml) {
                $line = Select-String -LiteralPath $libToml -Pattern '^\s*description\s*=' | Select-Object -First 1
                if ($line) { $desc = ($line.Line -replace '.*=\s*"([^"]*)".*', '$1') }
            }
            $vers[$v] = [ordered]@{
                description = $desc
                published   = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
                requires    = @()
                sha256      = $r.sha256
                tags        = @()
                url         = $r.url
                yanked      = ($r.deprecated -ne "")
            }
            $added++
        }
    }
    $packages[$nm] = $vers
}

$out = [ordered]@{
    packages = $packages
    schema   = $(if ($null -ne $old -and $old.ContainsKey("schema")) { [int]$old["schema"] } else { 1 })
    updated  = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
}
$json = $out | ConvertTo-Json -Depth 10
# ConvertTo-Json 在 pwsh 7 用 2 空格缩进；写回时不带 BOM
[System.IO.File]::WriteAllText($indexJson, $json + "`n", (New-Object System.Text.UTF8Encoding($false)))
Write-Host "index.json 已重建：$($names.Count) 个包（新条目 $added，沿用旧元数据 $kept）"

# ---- 4. 打印待推送清单 ----
Write-Host ""
Write-Host "待推送（$Registry 下的相对路径）："
foreach ($f in @("index.txt", "index.json")) { if (Test-Path (Join-Path $Registry $f)) { Write-Host "  $f" } }
foreach ($r in $rows) {
    $rel = $r.url -replace "/", "\"
    $zp = Join-Path $Registry $rel
    if (Test-Path $zp) { Write-Host ("  {0}  ({1:N0} B)" -f $rel, (Get-Item $zp).Length) }
}
Write-Host ""
Write-Host "推送要在装 GitHub Pages 的那个仓库里做（脚本不自动推送）："
Write-Host "  cd <Pages 仓库目录>"
Write-Host "  git add registry"
Write-Host "  git commit -m `"registry: 16 个包（+webkit/filekit/argkit）`""
Write-Host "  git push"
Write-Host ""
Write-Host "推完验证："
Write-Host "  curl -s https://everett131113.github.io/Impor/registry/index.txt | findstr /c:`"webkit`""
exit 0
