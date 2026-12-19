# rollback-v2.ps1 —— 把 VM 的嵌入钩子改动整体回退到 v2 之前
#
#   .\tools\rollback-v2.ps1            只体检：两份文件差多少行、备份在不在
#   .\tools\rollback-v2.ps1 -Restore   真回退（会先把你现在的版本另存一份）
#
# 回退做四件事，顺序不能反：
#   1. 把当前（带钩子的）imp_vm.c/h 存到 _lab\backup-before-v2\v2-keep\ —— 免得回退完又想要回来
#   2. 用备份覆盖 imp_vm.c / imp_vm.h
#   3. 把 imporc_core\src\embed 整个挪走（它依赖回退后不存在的 API，留着会编不过）
#   4. 重编 imp_vm.o 并跑 test_vm 验证
#
# 备份来源：_lab\backup-before-v2\{imp_vm.c.bak, imp_vm.h.bak}
#   注意：_lab 被 .gitignore 的 /_* 规则忽略，所以这套备份**不入库**。
#   换机器 clone 下来是没有备份的；这是有意的——回退能力属于本地运维，
#   不该让仓库里长期躺着一份"改之前的样子"。
# 注意：imporc.exe 不受影响（它是 impor\ccomp.c 转译器，不走这个 VM），所以不用回退它。

param(
    [switch]$Restore
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)

$root = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path -LiteralPath (Join-Path $root 'imporc_core'))) {
    # 从 imporc_core\tools 或仓库根调用都能用
    $root = $PSScriptRoot
    while ($root -and -not (Test-Path -LiteralPath (Join-Path $root 'imporc_core'))) {
        $root = Split-Path -Parent $root
    }
}
if (-not $root) { throw '找不到仓库根（向上找不到 imporc_core 目录）' }

$core   = Join-Path $root 'imporc_core'
$bak    = Join-Path $root '_lab\backup-before-v2'
$keep   = Join-Path $bak 'v2-keep'
$embed  = Join-Path $core 'src\embed'
$vmC    = Join-Path $core 'src\core\imp_vm.c'
$vmH    = Join-Path $core 'src\core\imp_vm.h'
$bakC   = Join-Path $bak 'imp_vm.c.bak'
$bakH   = Join-Path $bak 'imp_vm.h.bak'
$tcc    = Join-Path $root 'impor\tcc\win32\tcc.exe'

foreach ($p in @($bakC, $bakH)) {
    if (-not (Test-Path -LiteralPath $p)) { throw "缺少备份：$p" }
}

function Count-Diff($a, $b) {
    if (-not (Test-Path -LiteralPath $a) -or -not (Test-Path -LiteralPath $b)) { return -1 }
    $x = Get-Content -LiteralPath $a
    $y = Get-Content -LiteralPath $b
    $cmp = Compare-Object -ReferenceObject $x -DifferenceObject $y
    return ($cmp | Measure-Object).Count
}

Write-Host '=== 体检 ==='
Write-Host ("仓库根  : {0}" -f $root)
Write-Host ("备份    : {0}" -f $bak)
Write-Host ("imp_vm.c 与备份的差异行数 : {0}" -f (Count-Diff $vmC $bakC))
Write-Host ("imp_vm.h 与备份的差异行数 : {0}" -f (Count-Diff $vmH $bakH))
Write-Host ("src\embed 是否存在        : {0}" -f (Test-Path -LiteralPath $embed))

if (-not $Restore) {
    Write-Host ''
    Write-Host '只体检，没动任何文件。要真回退：.\tools\rollback-v2.ps1 -Restore'
    exit 0
}

Write-Host ''
Write-Host '=== 回退 ==='
New-Item -ItemType Directory -Force -Path $keep | Out-Null
Copy-Item -LiteralPath $vmC -Destination (Join-Path $keep 'imp_vm.c.v2') -Force
Copy-Item -LiteralPath $vmH -Destination (Join-Path $keep 'imp_vm.h.v2') -Force
Write-Host '[1/4] 当前版本已另存到 v2-keep'

Copy-Item -LiteralPath $bakC -Destination $vmC -Force
Copy-Item -LiteralPath $bakH -Destination $vmH -Force
Write-Host '[2/4] imp_vm.c / imp_vm.h 已恢复为改动前'

if (Test-Path -LiteralPath $embed) {
    $dis = Join-Path $bak 'v2-embed-disabled'
    if (Test-Path -LiteralPath $dis) { Remove-Item -LiteralPath $dis -Recurse -Force }
    Move-Item -LiteralPath $embed -Destination $dis
    Write-Host '[3/4] src\embed 已挪到 v2-embed-disabled（回退后它编不过，属正常）'
} else {
    Write-Host '[3/4] src\embed 本来就不在，跳过'
}

# 关键一步：嵌入层的目标文件也要挪走。留着它，链接时会报一堆
# undefined symbol 'imp_vm_set_out_hook' —— 因为回退后的 imp_vm.o 里已经没有这些函数。
$embObj = Join-Path $core 'build\obj\imp_embed_inproc.o'
if (Test-Path -LiteralPath $embObj) {
    Move-Item -LiteralPath $embObj -Destination (Join-Path $bak 'v2-embed-disabled\imp_embed_inproc.o') -Force
    Write-Host '      同时移走了 build\obj\imp_embed_inproc.o'
}

Push-Location $core
try {
    & $tcc -c -I src/ucd -I src/core 'src/core/imp_vm.c' -o 'build/obj/imp_vm.o'
    if ($LASTEXITCODE) { throw '重编 imp_vm.o 失败' }
    Write-Host '[4/4] imp_vm.o 已重编'
    $objs = Get-ChildItem 'build\obj\*.o' | Where-Object { $_.Name -notin @('imp.o', 'imp_embed_inproc.o') } | ForEach-Object { $_.FullName }
    & $tcc -I src/ucd -I src/core -o 'build/test_vm.exe' 'tests/test_vm.c' $objs
    if ($LASTEXITCODE) { throw '链接 test_vm 失败' }
    & 'build\test_vm.exe'
    Write-Host ("test_vm 退出码：{0}" -f $LASTEXITCODE)
} finally {
    Pop-Location
}

Write-Host ''
Write-Host '回退完成。想再回到 v2：把 v2-keep 里的两份文件拷回去、src\embed 挪回原位、重编 imp_vm.o。'
