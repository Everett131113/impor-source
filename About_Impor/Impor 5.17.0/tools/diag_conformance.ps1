# tools/diag_conformance.ps1 —— 诊断契约的一致性闸门（2026-12-19）
#
# 为什么单独一条闸门，而不是塞进 conformance\run_native.ps1：
#   run_native 的 errors\ 用例跑的是 impor\imporc.exe（自举编译器），它的错误
#   文案来自 bootstrap\imporc.impor，目前只有 10 个码；本轮的诊断契约
#   （ImpDiag 结构 + 45 码码表 + 六段式 + JSON）落在原生核心 imp.exe 上。
#   把两件事混在一个闸门里，只会让"到底哪一侧红了"变模糊。所以这里单开一条，
#   只管 imp.exe 的诊断输出，语料在 conformance\diag\*.json。
#
# 用法：
#   pwsh -File tools\diag_conformance.ps1              # 跑全部
#   pwsh -File tools\diag_conformance.ps1 -Only 2002   # 只跑名字/码含 2002 的
#   pwsh -File tools\diag_conformance.ps1 -Verbose     # 打印每条用例的实际码/行
#
# 判定（全部满足才算过）：
#   1. 退出码非 0（编译必须失败）；
#   2. stdout 是合法 JSON，schema 是 impor.diagnostics/1；
#   3. 第一条诊断的 code 等于 expect.code；
#   4. 行号等于 expect.line（写 0 表示不断言行号）；
#   5. 条数等于 expect.count（默认 1）—— 这条是"不许报连锁假错"的硬约束；
#   6. expect.must 里每个子串都出现在六段式文本里；
#   7. expect.mustnot 里每个子串都不出现。
#
# 干净用例（expect.clean = true）反过来判：退出码 0、count 0、items 为空。

param(
    [string]$Only = "",
    [switch]$Verbose
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$imp  = Join-Path $root 'imporc_core\build\imp.exe'
$dir  = Join-Path $root 'conformance\diag'

if (-not (Test-Path -LiteralPath $imp)) { throw "找不到 $imp，先跑 imporc_core\build.ps1 -NoTest" }
if (-not (Test-Path -LiteralPath $dir)) { throw "找不到语料目录 $dir" }

$utf8 = [Text.UTF8Encoding]::new($false)
$tmp  = Join-Path $env:TEMP ("impor_diag_" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$cases = @()
foreach ($f in (Get-ChildItem -LiteralPath $dir -Filter *.json | Sort-Object Name)) {
    $arr = [IO.File]::ReadAllText($f.FullName, $utf8) | ConvertFrom-Json
    foreach ($c in $arr) { $cases += $c }
}
if ($Only -ne "") { $cases = @($cases | Where-Object { $_.name -like "*$Only*" -or $_.expect.code -like "*$Only*" }) }
if ($cases.Count -eq 0) { throw "没有匹配的用例" }

$pass = 0
$bad  = [System.Collections.ArrayList]::new()

foreach ($c in $cases) {
    $srcFile = Join-Path $tmp ($c.name + '.impor')
    [IO.File]::WriteAllText($srcFile, $c.src, $utf8)

    # 运行期用例必须真的跑：--diag=json 是"只编译不执行"的检查模式，
    # 拿它测运行期错误会永远 exit=0（这条踩过一次）。
    $impArgs = if ($c.expect.runtime) { @($srcFile) } else { @('--diag=json', $srcFile) }
    # 每条用例用**自己的**输出文件：早先所有用例共用 o.txt/e.txt，上一轮的句柄
    # 还没刷完就被下一轮 Start-Process 截断，偶发拿到空 stdout（表现为
    # "schema= " 随机挂一条，重跑又过）。这类假失败比真失败更浪费时间。
    $outFile = $srcFile + '.out'
    $errFile = $srcFile + '.err'
    $p = Start-Process -FilePath $imp -ArgumentList $impArgs -NoNewWindow -PassThru `
        -RedirectStandardOutput $outFile -RedirectStandardError $errFile
    if (-not $p.WaitForExit(30000)) { $p.Kill(); [void]$bad.Add("$($c.name) : timeout"); continue }
    $out = [IO.File]::ReadAllText($outFile, $utf8)
    if (-not $out) {
        # 空 stdout 可能是句柄刷盘慢，重试一次再判定，避免抖动误报
        Start-Sleep -Milliseconds 120
        $out = [IO.File]::ReadAllText($outFile, $utf8)
    }

    $fail = $null
    $e = $c.expect

    # 运行期用例：编译过、执行时报错。输出是六段式文本（不是 JSON），
    # 所以只断言退出码、码、关键文案。
    if ($e.runtime) {
        if ($p.ExitCode -eq 0) { [void]$bad.Add("$($c.name) : 运行成功，应当报运行期错误"); continue }
        if (-not $out.Contains("[$($e.code)]")) { $fail = "输出里没有 [$($e.code)]" }
        if (-not $fail) {
            foreach ($m in @($e.must)) { if ($m -and -not $out.Contains($m)) { $fail = "缺少文案 '$m'"; break } }
        }
        if ($fail) { [void]$bad.Add("$($c.name) : $fail") }
        else { $pass++; if ($Verbose) { Write-Host ("  ok  " + $c.name + "  -> " + $e.code) -ForegroundColor DarkGray } }
        continue
    }

    if ($e.clean) {
        if ($p.ExitCode -ne 0) { $fail = "expected clean, exit=$($p.ExitCode)" }
        else {
            try { $j = $out | ConvertFrom-Json } catch { $fail = "stdout 不是 JSON" }
            if (-not $fail -and $j.count -ne 0) { $fail = "expected clean, count=$($j.count)" }
        }
        if (-not $fail) { $pass++; if ($Verbose) { Write-Host ("  ok  " + $c.name) -ForegroundColor DarkGray }; continue }
        [void]$bad.Add("$($c.name) : $fail")
        continue
    }

    if ($p.ExitCode -eq 0) { [void]$bad.Add("$($c.name) : 编译成功，应当失败"); continue }
    try { $j = $out | ConvertFrom-Json } catch { [void]$bad.Add("$($c.name) : stdout 不是合法 JSON"); continue }
    if ($j.schema -ne 'impor.diagnostics/1') { [void]$bad.Add("$($c.name) : schema=$($j.schema)"); continue }

    $wantCount = if ($null -ne $e.count) { [int]$e.count } else { 1 }
    if ($j.count -ne $wantCount) { $fail = "count=$($j.count)，期望 $wantCount" }
    $first = $j.items | Select-Object -First 1
    if (-not $fail -and -not $first) { $fail = "items 为空" }
    if (-not $fail -and $first.code -ne $e.code) { $fail = "code=$($first.code)，期望 $($e.code)" }
    if (-not $fail -and [int]$e.line -ne 0 -and $first.line -ne [int]$e.line) { $fail = "line=$($first.line)，期望 $($e.line)" }

    $blob = if ($first) { "$($first.what)`n$($first.why)`n$($first.fix)`n$($first.doc)`n$($first.exc)" } else { "" }
    if (-not $fail) {
        foreach ($m in @($e.must)) { if ($m -and -not $blob.Contains($m)) { $fail = "缺少文案 '$m'"; break } }
    }
    if (-not $fail) {
        foreach ($m in @($e.mustnot)) { if ($m -and $blob.Contains($m)) { $fail = "出现了不该有的文案 '$m'"; break } }
    }

    if ($fail) { [void]$bad.Add("$($c.name) : $fail") }
    else {
        $pass++
        if ($Verbose) { Write-Host ("  ok  " + $c.name + "  -> " + $first.code + " @L" + $first.line) -ForegroundColor DarkGray }
    }
}

Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("diag pass $pass / " + $cases.Count) -ForegroundColor $(if ($bad.Count -eq 0) { 'Green' } else { 'Yellow' })
if ($bad.Count -gt 0) {
    Write-Host ("fail " + $bad.Count) -ForegroundColor Red
    foreach ($x in $bad) { Write-Host ("  " + $x) }
    exit 1
}
exit 0
