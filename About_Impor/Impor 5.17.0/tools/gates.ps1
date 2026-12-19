#requires -Version 7
<#
  gates.ps1 — "全面超过 CPython" 五阶段闸门
  ---------------------------------------------------------------
  每个阶段一组可测指标，全部输出数字，不输出形容词。
  用法:
    pwsh tools/gates.ps1                 # 全跑（含 157 个一致性用例，约 4 分钟）
    pwsh tools/gates.ps1 -SkipTest       # 跳过用例，复用 _gates_test.log
    pwsh tools/gates.ps1 -Json out.json  # 额外导出机器可读结果
  退出码: 0 = 硬闸门全过; 1 = 有硬闸门未过
  口径提醒: G3 的对照物是"本机可用的 Python"，若那是发行版 Python 请以本机 3.11.5 复跑。
#>
param(
  [switch]$SkipTest,
  [string]$Json = ""
)

$ErrorActionPreference = 'Continue'
$Root  = Split-Path -Parent $PSScriptRoot
$Imp   = Join-Path $Root 'impor_native.exe'
$Cases = Join-Path $Root 'conformance\cases'
$Errs  = Join-Path $Root 'conformance\errors'
$Docs  = Join-Path $Root 'docs\errors.md'
$Tmp   = Join-Path $env:TEMP ("impor_gates_" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $Tmp | Out-Null

$rows = [System.Collections.Generic.List[object]]::new()
function Row($stage, $metric, $value, $unit, $gate, $pass) {
  $rows.Add([pscustomobject]@{ Stage=$stage; Metric=$metric; Value=$value; Unit=$unit; Gate=$gate; Pass=$pass })
  $flag = if ($pass -eq $true) { 'PASS' } elseif ($pass -eq $false) { 'FAIL' } else { '----' }
  "{0} {1,-26} {2,26} {3,-4} [{4}]" -f $stage, $metric, $value, $unit, $flag | Write-Host
}
function MinT([scriptblock]$b, [int]$n = 3) {
  $best = [double]::MaxValue
  for ($i = 0; $i -lt $n; $i++) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); & $b *> $null; $sw.Stop()
    if ($sw.Elapsed.TotalMilliseconds -lt $best) { $best = $sw.Elapsed.TotalMilliseconds }
  }
  return [math]::Round($best, 1)
}

Write-Host "`n=== G1 语义闭包 ===" -ForegroundColor Cyan

$log = Join-Path $Root '_gates_test.log'
if (-not $SkipTest) { & $Imp test 2>&1 | Tee-Object -FilePath $log | Out-Null }
$total = (Get-ChildItem -LiteralPath $Cases -Filter '*.impor' -File).Count
$passed = 0
if (Test-Path -LiteralPath $log) {
  $txt = Get-Content -LiteralPath $log -Raw
  if ($txt -match '用例\s*(\d+)\s*个[：:]\s*通过\s*(\d+)') { $total = [int]$Matches[1]; $passed = [int]$Matches[2] }
  elseif ($txt -match '通过\s*[:：]?\s*(\d+)') { $passed = [int]$Matches[1] }
}
Row 'G1' '一致性用例通过' "$passed/$total" '例' '>=95%' ($total -gt 0 -and $passed -ge [math]::Floor($total*0.95))

# 语义探针：语法均按 Impor 5.17 实际写法（无冒号、缩进块）
$probes = [ordered]@{
  'yield 生成器'  = "def gen()`n    yield 1"
  '装饰器 @'      = "@deco`ndef g()`n    return 1"
  '列表推导'      = "var a = [x for x in range(3)]"
  '字典推导'      = "var d = {x: x for x in range(3)}"
  '*args'         = "def f(*a)`n    return 1"
  '**kwargs'      = "def f(**k)`n    return 1"
  '元组解包'      = "var a, b = 1, 2"
  '切片'          = "print([1,2,3,4][1:3])"
  '闭包'          = "var mk = lambda x : (lambda y : x + y)`nprint(mk(1)(2))"
  '继承重写'      = "class A`n    def who()`n        return `"A`"`nclass B(A)`n    def who()`n        return `"B`"`nprint(new B().who())"
  'try/finally'   = "try`n    raise ValueError(`"x`")`ncatch e`n    print(`"c`")`nfinally`n    print(`"f`")"
  '任意精度整数'  = "print(2 * 1000000000000000000000000000000)"
  'Unicode 计数'  = "print(len(`"中文🙂`"))"
}
$hit = 0
foreach ($k in $probes.Keys) {
  $f = Join-Path $Tmp ("p" + [array]::IndexOf(@($probes.Keys), $k) + ".impor")
  Set-Content -LiteralPath $f -Value $probes[$k] -Encoding utf8
  & $Imp run $f --quiet *> $null
  if ($LASTEXITCODE -eq 0) { $hit++ } else { Write-Host ("       未过: {0}" -f $k) -ForegroundColor DarkYellow }
}
Row 'G1' 'CPython 语义探针' "$hit/$($probes.Count)" '项' '=100%' ($hit -eq $probes.Count)

$pyTest = $null
foreach ($c in @("C:\Python311\Lib\test","C:\Python313\Lib\test","$env:LOCALAPPDATA\Programs\Python\Python311\Lib\test","$env:LOCALAPPDATA\Programs\Python\Python313\Lib\test")) {
  if (Test-Path -LiteralPath (Join-Path $c 'test_grammar.py')) { $pyTest = $c; break }
}
if ($pyTest) {
  $ok = 0; $all = 0
  foreach ($n in @('test_grammar.py','test_operator.py','test_unicode.py')) {
    $src = Join-Path $pyTest $n
    if (Test-Path -LiteralPath $src) { $all++; & $Imp check $src *> $null; if ($LASTEXITCODE -eq 0) { $ok++ } }
  }
  Row 'G1' 'CPython 测试文件可编译' "$ok/$all" '个' '=100%' ($ok -eq $all)
} else {
  Row 'G1' 'CPython 测试套件' '未找到' '-' '装 3.11 完整版' $null
}

Write-Host "`n=== G2 生态桥 ===" -ForegroundColor Cyan

$py = Join-Path $Tmp 'real.py'
Set-Content -LiteralPath $py -Value "def f(x):`n    if x:`n        return [i for i in range(x)]`nprint(f(3))" -Encoding utf8
& $Imp run $py --quiet *> $null
$pyOk = ($LASTEXITCODE -eq 0)
Row 'G2' '直接运行 Python 源码' $(if ($pyOk) { '能' } else { '不能' }) '-' '能' $pyOk

$ffi = Join-Path $Tmp 'ffi.impor'
Set-Content -LiteralPath $ffi -Value "var lib = ffi_open(`"msvcrt.dll`")`nprint(lib)" -Encoding utf8
$fo = (& $Imp run $ffi --quiet 2>&1) -join ' '
Row 'G2' 'FFI dlopen' $(if ($fo -match 'msvcrt') { '通' } else { '断' }) '-' '通' ($fo -match 'msvcrt')

$npv = & python -c "import numpy;print(numpy.__version__)" 2>&1
Row 'G2' 'C-ABI 扩展(numpy)' $(if ($LASTEXITCODE -eq 0) { "CPython $npv 可装" } else { '未装' }) '-' 'Impor 能吃' $false
Row 'G2' 'pip 包可直接用' '0' '个' '>=1000' $false

Write-Host "`n=== G3 性能（对照：本机 python）===" -ForegroundColor Cyan

$loopI = Join-Path $Tmp 'loop.impor'; $loopP = Join-Path $Tmp 'loop.py'
Set-Content -LiteralPath $loopI -Value "var t = 0`nfor i in range(5000000)`n    t = t + i`nprint(t)" -Encoding utf8
Set-Content -LiteralPath $loopP -Value "t=0`nfor i in range(5000000):`n    t=t+i`nprint(t)" -Encoding utf8
$fibI = Join-Path $Tmp 'fib.impor'; $fibP = Join-Path $Tmp 'fib.py'
Set-Content -LiteralPath $fibI -Value "def fib(n)`n    if n < 2`n        return n`n    return fib(n-1) + fib(n-2)`nprint(fib(25))" -Encoding utf8
Set-Content -LiteralPath $fibP -Value "def fib(n):`n    if n<2: return n`n    return fib(n-1)+fib(n-2)`nprint(fib(25))" -Encoding utf8
$helI = Join-Path $Tmp 'h.impor'; $helP = Join-Path $Tmp 'h.py'
Set-Content -LiteralPath $helI -Value 'print("hi")' -Encoding utf8
Set-Content -LiteralPath $helP -Value 'print("hi")' -Encoding utf8

foreach ($c in @(
  @{ n='500万次循环'; i=$loopI; pex='loop.exe'; pyr=$loopP; gate=3.0; tag='ms' },
  @{ n='fib(25) 递归'; i=$fibI; pex='fib.exe';  pyr=$fibP; gate=2.0; tag='ms' },
  @{ n='冷启动 hello'; i=$helI; pex='hi.exe';   pyr=$helP; gate=2.0; tag='ms' }
)) {
  $exe = Join-Path $Tmp $c.pex
  & $Imp build $c.i -o $exe *> $null
  if (Test-Path -LiteralPath $exe) {
    $mi = MinT { & $exe }
    $mp = MinT { & python $c.pyr }
    $r = [math]::Round($mp / $mi, 2)
    Row 'G3' $c.n ("{0} vs {1} = {2}x" -f $mi, $mp, $r) $c.tag (">={0}x" -f $c.gate) ($r -ge $c.gate)
  }
}

Write-Host "`n=== G4 工程与部署 ===" -ForegroundColor Cyan

$codes = @()
foreach ($dir in @((Join-Path $Root 'impor'), (Join-Path $Root 'imporc_core\src'))) {
  if (Test-Path -LiteralPath $dir) {
    $codes += Get-ChildItem -LiteralPath $dir -Recurse -File -Include *.impor,*.c,*.h -ErrorAction SilentlyContinue |
      Select-String -Pattern 'E\d{4}' -AllMatches -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches.Value }
  }
}
$codes = $codes | Sort-Object -Unique
$docN = 0
if (Test-Path -LiteralPath $Docs) {
  $docN = ([regex]::Matches((Get-Content -LiteralPath $Docs -Raw), 'E\d{4}') | ForEach-Object { $_.Value } | Sort-Object -Unique).Count
}
Row 'G4' '错误码有文档' "$docN/$($codes.Count)" '个' '=100%' ($docN -eq $codes.Count)

$tri = 0; $ec = 0
Get-ChildItem -LiteralPath $Errs -Filter '*.impor' -File | ForEach-Object {
  $ec++
  $o = (& $Imp run $_.FullName 2>&1) -join "`n"
  if ($o -match '为什么' -and $o -match '修复' -and $o -match '文档') { $tri++ }
}
Row 'G4' '错误三段式覆盖' "$tri/$ec" '例' '=100%' ($tri -eq $ec)

$sz = (Get-Item -LiteralPath (Join-Path $Tmp 'hi.exe') -ErrorAction SilentlyContinue).Length
Row 'G4' 'hello 单文件体积' ([math]::Round($sz/1KB,0)) 'KB' '<=2000KB' ($sz -gt 0 -and $sz -le 2MB)

$h = & $Imp --help 2>&1 | Out-String
$pkg = @()
foreach ($line in ($h -split "`n")) {
  if ($line -match 'pkg\s+(.+)$') {
    $pkg += ([regex]::Matches($Matches[1], '\b(init|add|install|lock|list|check|remove|run)\b') | ForEach-Object { $_.Value })
  }
}
$pkg = $pkg | Sort-Object -Unique
Row 'G4' 'pkg 子命令' $pkg.Count '个' '>=5' ($pkg.Count -ge 5)

Write-Host "`n=== G5 不可替代性 ===" -ForegroundColor Cyan

$inf = Join-Path $Tmp 'inf.impor'
Set-Content -LiteralPath $inf -Value "var i = 0`nwhile true`n    i = i + 1" -Encoding utf8
$o1 = (& $Imp run $inf --quiet --steps 100000 2>&1) -join ' '
Row 'G5' '语句预算 --steps' $(if ($o1 -match 'E1020') { '生效' } else { '失效' }) '-' '生效' ($o1 -match 'E1020')
$o2 = (& $Imp run $inf --quiet --ms 300 2>&1) -join ' '
Row 'G5' '墙钟预算 --ms' $(if ($o2 -match 'E1021') { '生效' } else { '失效' }) '-' '生效' ($o2 -match 'E1021')

$ast = (& $Imp ast $helI 2>&1) -join ' '
$astOk = ($ast -match '"kind"\s*:\s*"program"')
Row 'G5' 'JSON AST 输出' $(if ($astOk) { '可用' } else { '不可用' }) '-' '可用' $astOk

$allow = Join-Path $Root '.impor\ffi_allow.json'
$allowN = 0
if (Test-Path -LiteralPath $allow) { $allowN = (Get-Content -LiteralPath $allow -Raw | ConvertFrom-Json).allow.Count }
Row 'G5' 'FFI 能力白名单' $allowN '个库' '>=10' ($allowN -ge 10)

$capNet = Test-Path -LiteralPath (Join-Path $Root 'docs\capabilities.md')
$hasSbom = Test-Path -LiteralPath (Join-Path $Root 'SBOM.json')
$hasVerify = Test-Path -LiteralPath (Join-Path $Root 'tools\verify_all.ps1')
Row 'G5' '审计资产' ("{0}+{1}" -f $(if($hasSbom){'SBOM'}else{'-'}), $(if($hasVerify){'verify_all'}else{'-'})) '-' '齐全' ($hasSbom -and $hasVerify)
Row 'G5' '能力文档' $(if ($capNet) { '有' } else { '无' }) '-' '有' $capNet

Write-Host ""
$fails = @($rows | Where-Object { $_.Pass -eq $false }).Count
$gates = @($rows | Where-Object { $null -ne $_.Pass }).Count
Write-Host ("硬闸门: {0}/{1} 通过" -f ($gates - $fails), $gates) -ForegroundColor $(if ($fails) { 'Yellow' } else { 'Green' })

if ($Json) { $rows | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $Json -Encoding utf8; Write-Host "JSON: $Json" }
Remove-Item -LiteralPath $Tmp -Recurse -Force -ErrorAction SilentlyContinue
exit ([int]($fails -gt 0))
