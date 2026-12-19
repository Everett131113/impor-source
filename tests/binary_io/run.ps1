# tests/binary_io/run.ps1 —— 二进制读写（filereadb / filewriteb / filewritebytes）的三后端口径
#
# 跑法（仓库根）：
#   pwsh -NoProfile -File tests\binary_io\run.ps1
#
# 为什么单独一个套件、不进 tests\builtin_math\run.ps1：
#   那两个套件是「VM == 自举编译产物」，而二进制读写在自举编译产物里**做不到**：
#   C 后端的字符串是 char *s + strlen，遇 0x00 就断。这是硬约束不是遗漏，
#   所以这里验三件不同的事：
#     1. VM（imp.exe）输出 == 期望（含 NUL / 0x1A / 0x80 / 0xFF 的 8 字节往返）
#     2. 解释器（python -m impor）输出 == 期望
#     3. 自举编译产物跑同一个脚本时，报的是**能照着办的错**（指路 VM + filewritebytes），
#        而不是"C 后端不认识这个内建函数"
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root

$vm = Join-Path $root 'imporc_core\build\imp.exe'
$seed = Join-Path $root 'impor\imporc.exe'
if (-not (Test-Path $vm)) { throw "缺少 $vm（先跑 imporc_core\build.ps1 -NoTest）" }
if (-not (Test-Path $seed)) { throw "缺少 $seed" }

$src = Join-Path $PSScriptRoot 'binio.impor'
$exp = Get-Content (Join-Path $PSScriptRoot 'binio.expected.txt') -Encoding utf8

$fail = 0
function Say($ok, $msg) {
    if ($ok) { "  [通过] $msg" } else { "  [失败] $msg"; $script:fail++ }
}

# 1) VM
$outVm = & $vm $src 2>&1 | ForEach-Object { "$_" }
Say ((($outVm -join "`n").TrimEnd()) -eq (($exp -join "`n").TrimEnd())) 'VM 输出与期望逐行相等'

# 2) 解释器
$env:PYTHONPATH = $root
$env:PYTHONIOENCODING = 'utf-8'
$outPy = & python -m impor $src 2>&1 | ForEach-Object { "$_" }
Say ((($outPy -join "`n").TrimEnd()) -eq (($exp -join "`n").TrimEnd())) '解释器输出与期望逐行相等'
Say ((($outPy -join "`n").TrimEnd()) -eq (($outVm -join "`n").TrimEnd())) 'VM 与解释器互相相等'

# 3) 自举编译产物：必须是一句能照着办的提示
$tmp = Join-Path $env:TEMP ("impor-binio-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$exe = Join-Path $tmp 'binio.exe'
& $seed build $src -o $exe > $null 2>&1
if (-not (Test-Path $exe)) { throw '自举编译失败（这一步本身就说明基线坏了）' }
$outBs = & $exe 2>&1 | ForEach-Object { "$_" }
$bsAll = $outBs -join "`n"
Say ($bsAll -match '只能在 VM') '自举产物报错指明「只能在 VM」'
Say ($bsAll -match 'filewritebytes') '自举产物报错给出可替代的 filewritebytes'
Say ($bsAll -notmatch '不认识这个内建函数') '自举产物没有退化成「不认识这个内建函数」'
Remove-Item -Recurse -Force $tmp, (Join-Path $root '_lab\binio_tmp') -ErrorAction SilentlyContinue

if ($fail -gt 0) { "结果：$fail 项失败"; exit 1 }
'结果：VM / 解释器一致，自举产物给出可执行提示'
exit 0
