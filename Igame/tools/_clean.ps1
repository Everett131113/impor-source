$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath 'C:\Users\41482\Desktop\Impor_Master_Files\Igame'

$keep = @('_engine_selftest.impor','_regression_matrix.impor')

# 1) 根目录下所有 _ 开头的临时件（保留两个测试主脚本）
$files = Get-ChildItem -File | Where-Object { $_.Name -like '_*' -and $keep -notcontains $_.Name }
# 2) 明确点名的杂物
$extra = @('out2.c','sand.c','zx_dbg.txt','zxsky_dc.txt','zxsky_log.txt')
foreach ($n in $extra) { $f = Get-Item -LiteralPath $n -ErrorAction SilentlyContinue; if ($f) { $files += $f } }

$n1 = 0; $b1 = 0
foreach ($f in $files) { $b1 += $f.Length; Remove-Item -LiteralPath $f.FullName -Force; $n1++ }

# 3) 空壳/杂物目录
$dirs = @('dist_probe','tmpprobe')
$n2 = 0
foreach ($d in $dirs) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force; $n2++ } }

# 4) games 里明确是开发残留的副本/模板
$stale = @('games\twentyfive\_pv_x1.impor','games\twentyfive\_pv_x2.impor','games\tianwen\_tmpl.impor','games\moba\_single_lane_bak.impor')
$n3 = 0
foreach ($s in $stale) { if (Test-Path -LiteralPath $s) { Remove-Item -LiteralPath $s -Force; $n3++ } }

# 5) 我这次核对用的临时截图
$shots = Get-ChildItem screenshots -File | Where-Object { $_.Name -like '_*.png' }
$n4 = 0
foreach ($f in $shots) { Remove-Item -LiteralPath $f.FullName -Force; $n4++ }

"根目录临时文件: $n1 个，释放 $([math]::Round($b1/1MB,1)) MB"
"临时目录: $n2 个"
"games 残留副本: $n3 个"
"临时截图: $n4 个"
"--- 剩余根目录文件 ---"
(Get-ChildItem -File).Count