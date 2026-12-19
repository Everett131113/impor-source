# task_score.ps1 —— "追平 Python"的可执行计分表
#
# 争议点：什么叫"生态追平了"？按包数量永远追不上（PyPI 50 万+）。
# 所以口径换成**任务**：同一个日常任务，Python 怎么写、Impor 能不能给出同样的输出。
# 每个任务目录里三个文件：
#   task.md    一句话说这个任务是什么
#   ref.py     Python 参考解（当预言机，不采信任何文档）
#   a.impor    Impor 写法
#
# 判定：
#   PASS         两边退出码 0 且 stdout 逐字节相同
#   DIFF         两边都跑通但输出不同（语义/接口不一致，比缺模块更麻烦）
#   GAP          跑不起来（编译错误 / 名字未定义 / 未知模块），附上第一处原因
#   TEST_BROKEN  连 Python 参考解都跑不过 —— 是我的用例写错了，不算语言的问题
#
# 用法：
#   pwsh -File tools\task_score.ps1
#   pwsh -File tools\task_score.ps1 -TaskDir bench\tasks -ImpExe imporc_core\build\imp.exe
#
# 退出码：永远是 0（这是测量工具，不是闸门）。数字红不红看表。

param(
    [string]$TaskDir = 'bench\tasks',
    [string]$ImpExe = 'imporc_core\build\imp.exe',
    [string]$OutDir = '_lab\scorecard'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $repo
$imp = if ([IO.Path]::IsPathRooted($ImpExe)) { $ImpExe } else { Join-Path $repo $ImpExe }
if (-not (Test-Path -LiteralPath $imp)) { throw "找不到 imp.exe：$imp" }
$dir = Join-Path $repo $TaskDir
if (-not (Test-Path -LiteralPath $dir)) { throw "找不到任务目录：$dir" }
$out = Join-Path $repo $OutDir
New-Item -ItemType Directory -Force -Path $out | Out-Null

function Norm($s) { if ($null -eq $s) { return '' } return ($s -replace "`r`n", "`n").TrimEnd() }

function Get-Reason($text) {
    if ($text -match '名字未定义：([^\s（(]+)') { return "名字未定义：" + $Matches[1] }
    if ($text -match '未知的模块：?([^\s，。]+)') { return "未知模块：" + $Matches[1] }
    if ($text -match '未实现[^。\n]{0,30}') { return $Matches[0] }
    # 2026-12-19 起 imp.exe 默认一次报全，首行变成「编译错误（共 N 条）：」，
    # 真正的第一处原因在下一段的「1) 第X行: … [Exxxx]」里，所以先认新格式。
    if ($text -match '(?m)^1\)\s*(第\d+行[^\n]{0,80})') { return "编译错误：" + $Matches[1].Trim() }
    if ($text -match '编译错误[：:]\s*([^\n]{0,60})') { return "编译错误：" + $Matches[1].Trim() }
    if ($text -match '运行错误:\s*第\d+行:\s*([^\n]{0,60})') { return $Matches[1].Trim() }
    $first = ($text -split "`n" | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($first) { return $first.Trim().Substring(0, [Math]::Min(60, $first.Trim().Length)) }
    return '（没有输出）'
}

$rows = @()
foreach ($d in (Get-ChildItem -LiteralPath $dir -Directory | Sort-Object Name)) {
    $py = Join-Path $d.FullName 'ref.py'
    $im = Join-Path $d.FullName 'a.impor'
    if (-not (Test-Path -LiteralPath $py) -or -not (Test-Path -LiteralPath $im)) { continue }
    $spec = if (Test-Path (Join-Path $d.FullName 'task.md')) { (Get-Content -LiteralPath (Join-Path $d.FullName 'task.md') -Raw).Trim() } else { '' }
    $extra = @()
    if (Test-Path (Join-Path $d.FullName 'args.txt')) { $extra = ((Get-Content -LiteralPath (Join-Path $d.FullName 'args.txt') -Raw).Trim() -split '\s+') }

    $pyOut = (& python $py @extra 2>&1 | Out-String); $pyCode = $LASTEXITCODE
    $imOut = (& $imp $im @extra 2>&1 | Out-String); $imCode = $LASTEXITCODE

    $p = Norm $pyOut; $q = Norm $imOut
    $verdict = 'GAP'; $reason = ''
    if ($pyCode -ne 0) {
        $verdict = 'TEST_BROKEN'; $reason = Get-Reason $p
    } elseif ($imCode -eq 0 -and $p -eq $q) {
        $verdict = 'PASS'
    } elseif ($imCode -eq 0) {
        $verdict = 'DIFF'; $reason = 'Python=' + ($p -replace "`n", ' / ') + '  Impor=' + ($q -replace "`n", ' / ')
        if ($reason.Length -gt 110) { $reason = $reason.Substring(0, 110) + '…' }
    } else {
        $verdict = 'GAP'; $reason = Get-Reason $q
    }

    $rows += [pscustomobject]@{
        任务 = $d.Name; 说明 = $spec; 判定 = $verdict; 原因 = $reason
        Python退出码 = $pyCode; Impor退出码 = $imCode
        Python输出 = $p; Impor输出 = $q
    }
}

$pass = @($rows | Where-Object { $_.判定 -eq 'PASS' }).Count
$diff = @($rows | Where-Object { $_.判定 -eq 'DIFF' }).Count
$gap = @($rows | Where-Object { $_.判定 -eq 'GAP' }).Count
$broken = @($rows | Where-Object { $_.判定 -eq 'TEST_BROKEN' }).Count
$total = $rows.Count
$rate = if ($total -gt 0) { [Math]::Round(100.0 * $pass / $total, 1) } else { 0 }

Write-Host ""
$rows | Format-Table -AutoSize -Property 任务, 判定, 原因 | Out-String -Width 200 | Write-Host
Write-Host ("通过 {0}/{1}（{2}%）  DIFF {3}  GAP {4}  用例自身失效 {5}" -f $pass, $total, $rate, $diff, $gap, $broken)

$report = [ordered]@{
    生成时间 = (Get-Date).ToString('yyyy-MM-ddTHH:mm:ssK')
    任务总数 = $total; 通过 = $pass; 语义不一致 = $diff; 跑不起来 = $gap; 用例失效 = $broken
    通过率 = "$rate%"
    目标 = '同一个日常任务，Python 与 Impor 输出逐字节相同'
    明细 = $rows
}
$json = Join-Path $out 'scorecard.json'
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $json -Encoding utf8

$sb = New-Object Text.StringBuilder
[void]$sb.AppendLine('# Impor 任务计分表')
[void]$sb.AppendLine('')
[void]$sb.AppendLine(('- 生成时间：{0}' -f $report.生成时间))
[void]$sb.AppendLine(('- 口径：同一个日常任务，Python 参考解与 Impor 写法输出逐字节相同才算 PASS'))
[void]$sb.AppendLine(('- **通过 {0}/{1}（{2}%）　DIFF {3}　GAP {4}**' -f $pass, $total, $rate, $diff, $gap))
[void]$sb.AppendLine('')
[void]$sb.AppendLine('| 任务 | 说明 | 判定 | 原因 |')
[void]$sb.AppendLine('|---|---|---|---|')
foreach ($r in $rows) {
    [void]$sb.AppendLine(('| `{0}` | {1} | {2} | {3} |' -f $r.任务, $r.说明, $r.判定, ($r.原因 -replace '\|', '/')))
}
[IO.File]::WriteAllText((Join-Path $out 'scorecard.md'), $sb.ToString(), (New-Object Text.UTF8Encoding($false)))
Write-Host ("JSON: {0}" -f $json)
