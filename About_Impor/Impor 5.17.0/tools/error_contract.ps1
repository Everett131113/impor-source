# error_contract.ps1 —— 错误码契约的可执行部分
#
# 对 diagnostics.py 里登记过的每个 E1xxx，用它的"最小复现"在两套后端上各跑一次，
# 看：① 真能触发这个码吗；② 两套后端给的是不是同一个码；③ 有没有卡死/静默给错值。
#
# 注意两个环境坑：
#   ① 两套 exe 都是 32 位、argv 走 ANSI，传含中文的绝对路径会乱码 → 一律用相对路径 + WorkingDirectory；
#   ② 不用 & 直接调（怕递归探针卡死），用 Start-Process + WaitForExit 超时强杀。
#
# 带资源上限的码（E1020–E1024）不在普通运行路径上触发，见
# examples/embed/rule-engine（预算掐断实测 100.3 ms，rc=-5）。

param([string]$RepoRoot = (Get-Location).Path)

$ErrorActionPreference = "Stop"
$imporc = Join-Path $RepoRoot "impor\imporc.exe"
$imp    = Join-Path $RepoRoot "imporc_core\build\imp.exe"
$work   = Join-Path $RepoRoot "_lab\errcontract"
if (-not (Test-Path -LiteralPath $work)) { New-Item -ItemType Directory -Path $work | Out-Null }
# E1010 需要「模块存在、但里面没有这个名字」：给两边各放一份同目录模块
Set-Content -LiteralPath (Join-Path $work "err_mod_a.impor") -Value @("var x = 1") -Encoding UTF8

# 码 -> 最小复现（逐行用 | 分隔）
$cases = @(
    @{ code = "E1001"; n = "div0";     c = 'var x = 10 / 0|print(x)' },
    @{ code = "E1002"; n = "typeerr";  c = 'var x = 1 + "a"|print(x)' },
    @{ code = "E1003"; n = "index";    c = 'var a = [1, 2]|print(a[5])' },
    @{ code = "E1004"; n = "key";      c = 'var d = {"a": 1}|print(d["b"])' },
    @{ code = "E1006"; n = "attr";     c = 'var x = 1|print(x.nope)' },
    @{ code = "E1007"; n = "assert";   c = 'expect(1, 2, "one")' },
    @{ code = "E1008"; n = "name";     c = 'print(nope)' },
    @{ code = "E1009"; n = "const";    c = 'const A = 1|A = 2' },
    @{ code = "E1010"; n = "import";   c = 'from err_mod_a import nope' },
    @{ code = "E1011"; n = "recur";    c = 'def f()|    return f()|f()' },
    @{ code = "E1012"; n = "overflow"; c = 'var x = 9223372036854775807 + 1|print(x)' }
)

function Get-Code($text) {
    if (-not $text) { return "（空）" }
    if ($text -match 'E(\d{4})') { return "E" + $Matches[1] }
    return "（无码）"
}

function Invoke-Timed($exe, [string[]]$argv, [string]$out, [string]$err, [int]$ms = 6000) {
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
    if (Test-Path -LiteralPath $err) { Remove-Item -LiteralPath $err -Force }
    $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $work `
                       -RedirectStandardOutput $out -RedirectStandardError $err `
                       -PassThru -NoNewWindow
    if (-not $p.WaitForExit($ms)) { try { $p.Kill() } catch {}; return @{ hang = $true; text = "" } }
    $t = ""
    if (Test-Path -LiteralPath $out) { $t += (Get-Content -LiteralPath $out -Raw -Encoding UTF8) }
    if (Test-Path -LiteralPath $err) { $t += (Get-Content -LiteralPath $err -Raw -Encoding UTF8) }
    return @{ hang = $false; text = ($t -replace '\s+', ' ').Trim() }
}

function Run-Boot($name, $code) {
    $src = "$name.b.impor"; $exe = "$name.b.exe"
    Set-Content -LiteralPath (Join-Path $work $src) -Value ($code -split '\|') -Encoding UTF8
    if (Test-Path -LiteralPath (Join-Path $work $exe)) { Remove-Item -LiteralPath (Join-Path $work $exe) -Force }
    $b = Invoke-Timed $imporc @("build", $src, "-o", $exe) "$work\$name.bc.out" "$work\$name.bc.err"
    if (-not (Test-Path -LiteralPath (Join-Path $work $exe))) {
        return @{ stage = "编译期"; code = (Get-Code $b.text); text = $b.text }
    }
    $r = Invoke-Timed (Join-Path $work $exe) @() "$work\$name.br.out" "$work\$name.br.err"
    if ($r.hang) { return @{ stage = "卡死"; code = "（超时）"; text = "" } }
    return @{ stage = "运行期"; code = (Get-Code $r.text); text = $r.text }
}

function Run-Vm($name, $code) {
    $src = "$name.v.impor"
    Set-Content -LiteralPath (Join-Path $work $src) -Value ($code -split '\|') -Encoding UTF8
    $r = Invoke-Timed $imp @($src) "$work\$name.vr.out" "$work\$name.vr.err"
    if ($r.hang) { return @{ stage = "卡死"; code = "（超时）"; text = "" } }
    return @{ stage = "运行期"; code = (Get-Code $r.text); text = $r.text }
}

$rows = @()
foreach ($c in $cases) {
    $b = Run-Boot $c.n $c.c
    $v = Run-Vm   $c.n $c.c
    $okB = ($b.code -eq $c.code)
    $okV = ($v.code -eq $c.code)
    $rows += [pscustomobject]@{
        期望 = $c.code; 探针 = $c.n
        自举阶段 = $b.stage; 自举 = $b.code; 自举符合 = if ($okB) { "是" } else { "否" }
        阶段 = $v.stage; 原生VM = $v.code; VM符合 = if ($okV) { "是" } else { "否" }
        两侧一致 = if ($b.code -eq $v.code) { "是" } else { "否" }
        自举实际输出 = if ($b.text.Length -gt 90) { $b.text.Substring(0, 90) } else { $b.text }
        VM实际输出   = if ($v.text.Length -gt 90) { $v.text.Substring(0, 90) } else { $v.text }
    }
    "{0,-7} {1,-9} boot={2,-9}[{3}]  vm={4,-9}[{5}]" -f $c.code, $c.n, $b.code,
        $(if ($okB) { "对" } else { "错" }), $v.code, $(if ($okV) { "对" } else { "错" })
}

$csv = Join-Path $work "error_contract.csv"
$rows | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8
""
"自举符合 {0}/{1}   原生符合 {2}/{3}   两侧一致 {4}/{5}" -f `
    (@($rows | Where-Object { $_.自举符合 -eq "是" }).Count), $rows.Count, `
    (@($rows | Where-Object { $_.VM符合 -eq "是" }).Count), $rows.Count, `
    (@($rows | Where-Object { $_.两侧一致 -eq "是" }).Count), $rows.Count
"CSV: $csv"
"（E1099 是宿主急停码，只有嵌入宿主能触发：imp_vm_request_break → RuntimeError [E1099]。"
"  命令行没有「外部叫停」的入口，硬凑一个 print(1) 只是在测『没有错误』，所以不计入本表。）"
