# parity_probe.ps1 —— 逐条实测两套后端的表现差异
#
# 每条探针单独编、单独跑，因为其中几条在一侧是编译错误（会中断整个脚本）。
# 输出 docs/后端一致表 用的证据；不改仓库源码。

param(
    [string]$RepoRoot = (Get-Location).Path,
    # 默认验默认发行物 imporc_core\build\imp.exe（2026-12-18 起是 64 位）。
    # 想验 32 位基线：-ImpExe imporc_core\build32\imp.exe（相对 $RepoRoot）。
    # 注意别叫 $Imp：PowerShell 变量名不分大小写，那个名字已经是 VM 的可执行文件路径。
    [string]$ImpExe = ""
)

$ErrorActionPreference = "Stop"
$imporc = Join-Path $RepoRoot "impor\imporc.exe"
if ($ImpExe) {
    $imp = if ([IO.Path]::IsPathRooted($ImpExe)) { $ImpExe } else { Join-Path $RepoRoot $ImpExe }
} else {
    $imp = Join-Path $RepoRoot "imporc_core\build\imp.exe"
}
# 证据文件名跟真实架构走，不跟"有没有传参数"走：默认产物已经是 64 位，
# 再按参数有无命名会把两份证据写成同一个名字。
$impArch = 'unknown'
if (Test-Path -LiteralPath $imp) {
    $peb = [IO.File]::ReadAllBytes($imp)
    $pem = [BitConverter]::ToUInt16($peb, [BitConverter]::ToInt32($peb, 0x3C) + 4)
    $impArch = switch ($pem) { 0x8664 { '64' } 0x014C { '32' } default { 'unknown' } }
}
$work   = Join-Path $RepoRoot "_lab\parity"
if (-not (Test-Path -LiteralPath $work)) { New-Item -ItemType Directory -Path $work | Out-Null }

$cases = @(
    @{ n = "bool-print";    c = 'print(1 < 2)|print(1 > 2)' },
    @{ n = "nil-print";     c = 'var x = nil|print(x)' },
    @{ n = "type-nil";      c = 'print(type(nil))' },
    @{ n = "default-arg";   c = 'def f(a, b = 7)|    return a + b|print(f(1))|print(f(1, 2))' },
    @{ n = "strbyte";       c = 'print(strbyte("abc", 0))|print(strbyte("中", 0))' },
    @{ n = "strcut";        c = 'print(strcut("abcdef", 1, 3))' },
    @{ n = "str-slice";     c = 'var s = "abcdef"|print(s[1:3])' },
    @{ n = "to-num";        c = 'print(to_num("120"))|print(to_num("3.5"))' },
    @{ n = "num";           c = 'print(num("120"))' },
    @{ n = "to-float";      c = 'print(to_float("3.5"))' },
    @{ n = "dict-remove";   c = 'var d = {"a": 1, "b": 2}|d.remove("a")|print(d)|print(len(d))' },
    @{ n = "nested-alias";  c = 'var inner = {"n": 1}|var wrap = {"in": inner}|inner["n"] = 5|print(wrap)' },
    @{ n = "dict-set-ret";  c = 'var d = {}|print(d.set("k", 1))|print(d)' },
    @{ n = "str-methods";   c = 'print("AB".lower())' },
    @{ n = "sci-literal";   c = 'print(1.0e3)' },
    @{ n = "power-op";      c = 'print(2 ** 10)' },
    @{ n = "method-default"; c = 'class P|    def __init__(self, x = 3, y = 4)|        set self.x = x|        set self.y = y|    def scale(self, k = 10)|        return self.x * k|var a = P()|print(a.x, a.y, a.scale())|var b = P(7)|print(b.x, b.scale(3))' },
    @{ n = "chain-method";  c = 'class P|    def __init__(self, x = 3)|        set self.x = x|    def scale(self, k = 10)|        return self.x * k|print(P(7).scale(3))' },
    @{ n = "closure-default"; c = 'def outer(n)|    def pick(a = 1, b = 100)|        return a + b + n|    return pick|var f = outer(5)|print(f(), f(2), f(2, 3))' },
    @{ n = "fvalue-default";  c = 'def g(a, b = 5)|    return a * b|var h = g|print(h(2), h(2, 3))' },
    @{ n = "args-empty";     c = 'print(len(args()))
print(args())' },
    @{ n = "bitops-64";      c = 'print(1 << 31)|print(-1 & 4294967295)|print(2147483648 >> 1)|print(2 ^ 4294967295)' },
    @{ n = "strbytes-utf8";  c = 'print(strbytes("中文"))|print(len(strbytes("中文")))' },
    @{ n = "bool-vs-int";     c = 'print(true == 1)|print(false == 0)|print(true == true)|print(true != 1)|var a = [1, true, 1, 0]|print(a.count(true), a.count(1), a.count(1.0))|print(a.index(true))|if true in a|    print("in-hit")' },
    @{ n = "forin-dict";      c = 'var d = {"a": 1, "b": 2}|var n = 0|for k in d|    print(k)|    n += 1|print(n)|var l = [10, 20]|for x in l|    print(x)|for c in "中文"|    print(c)' }
)

function Run-One($name, $code, $backend) {
    $src = Join-Path $work "$name.$backend.impor"
    $exe = Join-Path $work "$name.$backend.exe"
    if (Test-Path -LiteralPath $exe) { Remove-Item -LiteralPath $exe -Force }
    Set-Content -LiteralPath $src -Value ($code -split ([regex]::Escape("|"))) -Encoding UTF8
    if ($backend -eq "boot") {
        $co = & $imporc "build" $src -o $exe 2>&1
        if (-not (Test-Path -LiteralPath $exe)) {
            $m = ($co -join " ") -replace '\s+', ' '
            if ($m -match '第\s*(\d+)\s*行[：:]\s*([^ ]+)') { return "编译失败: " + $Matches[2] }
            return "编译失败: " + $m.Substring(0, [Math]::Min(70, $m.Length))
        }
        $out = & $exe 2>&1
    } else {
        $out = & $imp $src 2>&1
    }
    $text = ($out -join " | ") -replace '\s+', ' '
    if ($text.Length -gt 80) { $text = $text.Substring(0, 80) + "..." }
    return $text
}

$rows = @()
foreach ($case in $cases) {
    $b = Run-One $case.n $case.c "boot"
    $v = Run-One $case.n $case.c "vm"
    $same = ($b -eq $v)
    $rows += [pscustomobject]@{
        探针 = $case.n
        自举 = $b
        原生VM = $v
        一致 = if ($same) { "是" } else { "否" }
    }
    "{0,-14} {1,-5} boot=[{2}] vm=[{3}]" -f $case.n, $(if ($same) { "同" } else { "异" }), $b, $v
}

# 64 位产物单独留一份证据，别覆盖 32 位那份
$csv = Join-Path $work ("parity" + $impArch + ".csv")
$rows | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8
""
"不一致 " + (@($rows | Where-Object { $_.一致 -eq "否" }).Count) + " / " + $rows.Count
"CSV: $csv"

# ---- 白名单闸门（5.22 起）：差异必须"在册"，收口必须"销账" ----
# 规则来自一个真实教训：靠人眼盯"不一致 1 / 21"这种数字，迟早会变成 3/25 还没人发现。
# 因此差异必须写进 tools\parity_allow.txt（每条带账目号与到期版本），
# 出现未登记的差异 = 失败；登记了却已经一致 = 也算失败（防白名单腐烂）。
$allowPath = Join-Path $RepoRoot "tools\parity_allow.txt"
$allowed = @{}
if (Test-Path -LiteralPath $allowPath) {
    foreach ($line in Get-Content -LiteralPath $allowPath -Encoding UTF8) {
        $t = $line.Trim()
        if ($t -eq "" -or $t.StartsWith("#")) { continue }
        $name = ($t -split '\s+')[0]
        if ($name) { $allowed[$name] = $t }
    }
}

$diff = @($rows | Where-Object { $_.一致 -eq "否" } | ForEach-Object { $_.探针 })
$unknown = @($diff | Where-Object { -not $allowed.ContainsKey($_) })
$allNames = @($rows | ForEach-Object { $_.探针 })
$stale   = @()
$ghost   = @()
foreach ($k in $allowed.Keys) {
    if ($allNames -notcontains $k) { $ghost += $k }        # 探针被改名/删除，白名单留下死条目
    elseif ($diff -notcontains $k) { $stale += $k }        # 已经一致却没销账
}

""
"白名单：在册 $($allowed.Count) 条，本次差异 $($diff.Count) 条"
if ($stale.Count -gt 0) { "  [销账] 已一致但仍挂在白名单里：$($stale -join ', ')" }
if ($ghost.Count -gt 0) { "  [幽灵] 白名单里的探针已不存在：$($ghost -join ', ')" }
if ($unknown.Count -gt 0) { "  [未登记] 新差异没有账目：$($unknown -join ', ')" }

if ($unknown.Count -gt 0 -or $stale.Count -gt 0 -or $ghost.Count -gt 0) {
    ""
    "判定：不通过 —— 差异必须在 tools\parity_allow.txt 登记（带账目号与到期版本），收口后要删掉那行。"
    exit 1
}
"判定：通过 —— 差异全部在册，无未登记、无遗留账目"
exit 0
