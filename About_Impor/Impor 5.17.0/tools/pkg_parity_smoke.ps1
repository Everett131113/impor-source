#Requires -Version 7
<#
pkg_parity_smoke.ps1 —— 12 个真实包的两后端一致性回归

做什么：
  1. 从 dist\registry 安装 12 个包到临时项目（走真实 pkg add 链路）；
  2. 跑一段覆盖全部公开 API 的断言脚本，分别用 VM（imp.exe）与 Python 后端；
  3. 逐行 diff 两份输出，任何一行不同即 FAIL。

为什么要有这个脚本：
  包是给别人用的，"在我机器上能跑"不算证据。这个脚本每次都从静态索引重新装，
  再把两个后端的输出逐字比 —— 只要哪天某个内建在一端变了行为，这里立刻红。

用法：
  pwsh -File tools\pkg_parity_smoke.ps1
  pwsh -File tools\pkg_parity_smoke.ps1 -Keep   # 保留临时目录便于排查
#>
param([switch]$Keep)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Reg  = Join-Path $Root 'dist\registry'
$Vm   = Join-Path $Root 'imporc_core\build\imp.exe'
$Pkgs = @('strkit','mathx','arrx','datex','jsonx','csvx','ini','uuidx','hashx','urlx','logx','retryx')

$fail = 0
function Ok($name, $cond, $detail = '') {
    if ($cond) { "  [OK]   $name  $detail" } else { "  [FAIL] $name  $detail"; $script:fail++ }
}

if (-not (Test-Path $Vm)) { throw "找不到 VM 产物：$Vm（先跑 imporc_core\build.ps1）" }
if (-not (Test-Path (Join-Path $Reg 'index.json'))) { throw "找不到静态索引：$Reg\index.json" }

$env:PYTHONPATH = $Root
$T = Join-Path ([IO.Path]::GetTempPath()) ("impor_pkg_parity_" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $T | Out-Null

try {
    "== 1. 索引里的包 =="
    $idx = Get-Content (Join-Path $Reg 'index.json') -Raw | ConvertFrom-Json
    $names = @($idx.packages.PSObject.Properties.Name)
    Ok '索引可读' ($names.Count -ge 12) ("$($names.Count) 个包")

    "== 2. 安装 12 个包（真实 pkg add）=="
    Set-Content (Join-Path $T 'impor.toml') -Encoding utf8 -Value @'
[project]
name = "parity_app"
version = "0.1.0"
entry = "main.impor"
sandbox_default = false

[module_search_paths]
paths = ["./lib"]

[dependencies]
'@
    $env:IMPOR_REGISTRY = $Reg
    Push-Location $T
    foreach ($p in $Pkgs) {
        $out = python -m impor pkg add $p 2>&1
        Ok "add $p" ($LASTEXITCODE -eq 0) ($out | Select-Object -Last 1)
    }
    Pop-Location
    Ok 'lib 下 12 个目录' ((Get-ChildItem (Join-Path $T 'lib') -Directory -ErrorAction SilentlyContinue).Count -ge 12)

    "== 3. 断言脚本（覆盖 12 包公开 API）=="
    $log = Join-Path $T 'a.log'
    $logFwd = $log.Replace('\', '/')
    $body = @'
import strkit
import mathx
import arrx
import datex
import jsonx
import csvx
import ini
import uuidx
import hashx
import urlx
import logx
import retryx

def boom()
    return 10 / 0

def fine()
    return 42

print("strkit.repeat=" + strkit.repeat("ab", 3))
print("strkit.center=[" + strkit.center("ab", 6, "-") + "]")
print("strkit.truncate=" + strkit.truncate("abcdefgh", 5, "..."))
print("strkit.word_count=" + str(strkit.word_count("  a b  c ")))
print("strkit.slug=" + strkit.slug("Hello  World  Impor"))
print("strkit.title=" + strkit.title("hello world"))
print("mathx.pow=" + str(mathx.pow_int(2, 10)))
print("mathx.sqrt9=" + str(mathx.sqrt(9)))
print("mathx.round_to=" + str(mathx.round_to(2.5678, 2)))
print("mathx.mean=" + str(mathx.mean([1, 2, 3, 4])))
print("mathx.median_even=" + str(mathx.median([1, 2, 3, 4])))
print("mathx.stdev=" + str(mathx.round_to(mathx.stdev([2, 4, 4, 4, 5, 5, 7, 9]), 4)))
print("mathx.pct=" + str(mathx.pct(1, 4)))
var chunks = arrx.chunk([1, 2, 3, 4, 5], 2)
print("arrx.chunk=" + str(len(chunks)) + "x" + str(len(chunks[0])) + "/" + str(len(chunks[2])))
print("arrx.flatten=" + str(arrx.flatten([[1, 2], [3]])))
print("arrx.unique=" + str(arrx.unique([1, 2, 1, 3, 2])))
print("arrx.compact=" + str(arrx.compact([1, nil, 2, ""])))
print("arrx.first_last=" + str(arrx.first([], -1)) + str(arrx.last([7, 8], -1)))
print("datex.leap=" + str(datex.is_leap(2024)) + str(datex.is_leap(1900)))
print("datex.dim=" + str(datex.days_in_month(2024, 2)))
print("datex.doy=" + str(datex.day_of_year(2026, 12, 19)))
print("datex.between=" + str(datex.days_between(2026, 12, 19, 2026, 12, 20)))
print("datex.iso=" + datex.iso(2026, 12, 1))
print("jsonx.get=" + str(jsonx.get("\{\"a\": 1\}", "a", -1)))
print("jsonx.get_bad=" + str(jsonx.get("not json", "a", -1)))
print("jsonx.keys=" + str(jsonx.keys("\{\"a\": 1, \"b\": 2\}")))
print("jsonx.has=" + str(jsonx.has("\{\"a\": 1\}", "a")) + str(jsonx.has("\{\"a\": 1\}", "z")))
print("jsonx.is_json=" + str(jsonx.is_json("\{\"a\": 1\}")) + str(jsonx.is_json("nope")))
var row = csvx.parse_line("a,\"b,c\",d", ",")
print("csvx.parse=" + str(len(row)) + "/" + row[1])
print("csvx.to_line=" + csvx.to_line(["x", "y,z"], ","))
print("csvx.table=" + str(len(csvx.parse("a,b\nc,d", ","))))
var cfg = ini.parse("[db]\nhost = localhost\nport = 5432\n[log]\nlevel=info")
print("ini.host=" + cfg["db.host"])
print("ini.get=" + ini.get(cfg, "log", "level", "?"))
print("ini.miss=" + ini.get(cfg, "x", "y", "dflt"))
print("ini.sections=" + str(ini.sections(cfg)))
var id1 = uuidx.new_id()
print("uuidx.len=" + str(len(id1)) + " dashes=" + str(strcount(id1, "-")))
print("uuidx.short=" + str(len(uuidx.short(10))))
print("hashx.fnv=" + str(hashx.fnv1a32("abc")))
print("hashx.djb2=" + str(hashx.djb2("abc")))
print("hashx.bucket=" + str(hashx.bucket("user:42", 8)))
print("hashx.hex32=" + hashx.hex32(hashx.fnv1a32("abc")))
var u = urlx.parse("https://impor.example.com/a/b?x=1&y=2")
print("urlx.scheme=" + u["scheme"] + " host=" + u["host"] + " path=" + u["path"])
print("urlx.q=" + urlx.query_get("https://h/p?x=1&y=2", "y"))
print("urlx.join=" + urlx.join("https://h/api/", "/users"))
var lp = "@LOGPATH@"
filewrite(lp, "")
logx.info(lp, "start")
logx.warn(lp, "slow")
logx.error(lp, "boom")
print("logx.tail=" + str(logx.tail(lp, 2)))
print("logx.line=" + logx.line("info", "hi"))
print("retryx.try_ok=" + str(retryx.try_call(fine, -1)))
print("retryx.try_bad=" + str(retryx.try_call(boom, -1)))
print("retryx.attempt=" + str(retryx.attempt(boom, 3, -1)))
print("retryx.ok=" + str(retryx.ok(boom)) + str(retryx.ok(fine)))
print("retryx.err_nonempty=" + str(len(retryx.last_error(boom)) > 0))
'@
    $body = $body.Replace('@LOGPATH@', $logFwd)
    Set-Content (Join-Path $T 'main.impor') -Encoding utf8 -Value $body

    $env:PYTHONPATH = $Root
    Push-Location $T
    & $Vm (Join-Path $T 'main.impor') 2>&1 | ForEach-Object { "$_" } | Set-Content (Join-Path $T 'vm.txt') -Encoding utf8
    $vmExit = $LASTEXITCODE
    python -m impor (Join-Path $T 'main.impor') 2>&1 | ForEach-Object { "$_" } | Set-Content (Join-Path $T 'py.txt') -Encoding utf8
    $pyExit = $LASTEXITCODE
    Pop-Location

    Ok 'VM 退出码 0' ($vmExit -eq 0) "exit=$vmExit"
    Ok 'Python 退出码 0' ($pyExit -eq 0) "exit=$pyExit"

    "== 4. 逐行比对 =="
    $vmLines = @(Get-Content (Join-Path $T 'vm.txt'))
    $pyLines = @(Get-Content (Join-Path $T 'py.txt'))
    Ok '输出行数相同' ($vmLines.Count -eq $pyLines.Count) ("vm=$($vmLines.Count) py=$($pyLines.Count)")
    $diff = @()
    for ($i = 0; $i -lt [Math]::Min($vmLines.Count, $pyLines.Count); $i++) {
        if ($vmLines[$i] -ne $pyLines[$i]) { $diff += "第 $($i+1) 行：vm=[$($vmLines[$i])] py=[$($pyLines[$i])]" }
    }
    Ok '逐行逐字一致' ($diff.Count -eq 0) $(if ($diff.Count) { $diff -join ' | ' } else { "$($vmLines.Count) 行完全相同" })

    "== 5. 断言内容抽查（防止两端一起算错）=="
    $key = @{
        'hashx.fnv='      = 440920331          # 标准 FNV-1a("abc") = 0x1a47e90b
        'hashx.hex32='    = '1a47e90b'
        'mathx.pow='      = 1024
        'mathx.sqrt9='    = '3.0'
        'datex.doy='      = 353               # 2026-12-19 是年内第 353 天
        'csvx.parse='     = '3/b,c'           # 引号内逗号不分割
    }
    foreach ($k in $key.Keys) {
        $hit = $vmLines | Where-Object { $_ -like "$k*" } | Select-Object -First 1
        Ok "抽查 $k" ($hit -eq ($k + $key[$k])) $hit
    }

    ""
    if ($fail -eq 0) { "判定：通过（12 个包 × 2 后端，零差异）" } else { "判定：$fail 项失败" }
}
finally {
    if (-not $Keep) { Remove-Item -Recurse -Force $T -ErrorAction SilentlyContinue }
    else { "临时目录保留：$T" }
}

exit $(if ($fail -eq 0) { 0 } else { 1 })
