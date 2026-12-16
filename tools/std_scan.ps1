# 扫描所有 std 模块：import std.<m> as m + 简单调用，验证 imporc 能否内联编译并运行
param([string]$Compiler = "bootstrap\imporc.exe")
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$oc = Join-Path $root $Compiler
$mods = @('json', 'str', 'path', 'process', 'time', 'math', 'os', 'mem', 'netbin', 'ipc', 'httpd', 'bytes')
foreach ($m in $mods) {
    $src = @(
        "import std.$m as m",
        "print(`"ok $m`")"
    )
    $f = "_s_$m.impor"
    Set-Content -LiteralPath (Join-Path $root $f) -Value $src -Encoding utf8
    # 每次构建前清掉 out2 中间产物：编译失败时旧的 out2.c 会被 tcc 再编一遍，
    # 报出一堆和本次源码无关的错（排查时被误导过）。
    foreach ($stale in @('out2.c', 'out2.exe', 'out2_tcc.exe')) {
        Remove-Item -LiteralPath (Join-Path $root $stale) -Force -ErrorAction SilentlyContinue
    }
    $out = & $oc build $f -o "_s_$m.exe" 2>&1
    $exe = Join-Path $root "_s_$m.exe"
    if ($LASTEXITCODE -eq 0 -and (Test-Path $exe)) {
        $r = (& $exe 2>&1 | Select-Object -First 1)
        "OK   $m -> $r"
    }
    else {
        $first = ($out | Select-Object -First 1)
        "FAIL $m -> $first"
    }
}