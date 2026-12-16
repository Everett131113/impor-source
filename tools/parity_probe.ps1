# parity_probe.ps1 —— 逐条实测两套后端的表现差异
#
# 每条探针单独编、单独跑，因为其中几条在一侧是编译错误（会中断整个脚本）。
# 输出 docs/后端一致表 用的证据；不改仓库源码。

param([string]$RepoRoot = (Get-Location).Path)

$ErrorActionPreference = "Stop"
$imporc = Join-Path $RepoRoot "impor\imporc.exe"
$imp    = Join-Path $RepoRoot "imporc_core\build\imp.exe"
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
    @{ n = "power-op";      c = 'print(2 ** 10)' }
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

$csv = Join-Path $work "parity.csv"
$rows | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8
""
"不一致 " + (@($rows | Where-Object { $_.一致 -eq "否" }).Count) + " / " + $rows.Count
"CSV: $csv"
