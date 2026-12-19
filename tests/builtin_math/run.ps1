# 42 个数值内建的两后端对拍（2026-12-19）
#
# 跑法（仓库根）：
#   pwsh -NoProfile -File tests\builtin_math\run.ps1
#
# 三件事都要求逐字节相等：
#   1. VM（imporc_core\build\imp.exe）输出 == 期望输出
#   2. 自举产物输出 == 期望输出
#   3. 两个后端互相相等（第 1、2 条成立时自动成立，仍单独判，失败时能看是谁偏了）
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root

$vm = Join-Path $root 'imporc_core\build\imp.exe'
$seed = Join-Path $root 'impor\imporc.exe'
if (-not (Test-Path $vm))   { throw "缺少 $vm（先跑 imporc_core\build.ps1 -NoTest）" }
if (-not (Test-Path $seed)) { throw "缺少 $seed" }

$cases = @('math42', 'numfmt', 'neg_zero', 'strseq', 'sortfind')
$tmp = Join-Path $env:TEMP ("impor-bi-math-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$fail = 0
foreach ($c in $cases) {
    $src = Join-Path $PSScriptRoot "$c.impor"
    $exp = Get-Content (Join-Path $PSScriptRoot "$c.expected.txt") -Encoding utf8

    $outVm = & $vm $src 2>&1 | ForEach-Object { "$_" }
    $exe = Join-Path $tmp "$c.exe"
    & $seed build $src -o $exe > $null 2>&1
    if (-not (Test-Path $exe)) { throw "自举编译失败：$c" }
    $outBs = & $exe 2>&1 | ForEach-Object { "$_" }

    $okVm = ($outVm -join "`n") -eq ($exp -join "`n")
    $okBs = ($outBs -join "`n") -eq ($exp -join "`n")
    $okBoth = ($outVm -join "`n") -eq ($outBs -join "`n")

    $mark = if ($okVm -and $okBs -and $okBoth) { '通过' } else { '失败'; }
    "{0,-10} VM={1,-4} 自举={2,-4} 互等={3,-4} 行数 {4}  {5}" -f $c,
        $(if ($okVm) { 'OK' } else { 'DIFF' }),
        $(if ($okBs) { 'OK' } else { 'DIFF' }),
        $(if ($okBoth) { 'OK' } else { 'DIFF' }),
        $outVm.Count, $mark
    if ($mark -eq '失败') {
        $fail++
        for ($i = 0; $i -lt [Math]::Max($exp.Count, $outVm.Count); $i++) {
            $e = if ($i -lt $exp.Count) { $exp[$i] } else { '<缺行>' }
            $v = if ($i -lt $outVm.Count) { $outVm[$i] } else { '<缺行>' }
            $b = if ($i -lt $outBs.Count) { $outBs[$i] } else { '<缺行>' }
            if ($e -ne $v -or $e -ne $b) {
                "  行 $($i + 1): 期望=$e  VM=$v  自举=$b"
            }
        }
    }
}

Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
if ($fail -gt 0) { "结果：$fail 个用例失败"; exit 1 }
"结果：$($cases.Count) 个用例、两后端逐行全等"
exit 0
