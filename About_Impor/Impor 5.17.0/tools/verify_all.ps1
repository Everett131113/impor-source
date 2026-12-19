# verify_all.ps1 —— 一条命令跑完全部闸门，出一份带哈希的评审报告
#
# 为什么要有这个脚本：把"我本机能跑"变成"任何人一条命令能复核"。
# 四道闸门本来就都在，但分散在四个脚本、四份输出、四套说法。安全评审要的
# 不是四段口头结论，是一页纸：跑了什么、结论、每个产物的 SHA-256、什么时间、
# 哪个 commit。这份脚本只做三件事——按顺序调它们、收集结论、把哈希和时间钉上去。
#
# 用法：
#   pwsh -File tools\verify_all.ps1
#   pwsh -File tools\verify_all.ps1 -OutDir C:\evidence -SkipBootstrap
#   pwsh -File tools\verify_all.ps1 -ImpExe imporc_core\build32\imp.exe   # 验 32 位基线
#
# 产物（默认落 _lab\evidence\）：
#   report.json   机读：每条闸门的退出码/耗时/解析出的关键数字 + 全部哈希
#   report.md     人读：可直接贴进评审文档的一页
#   logs\*.txt    每个闸门的原始输出（贴报告时引"原文"用）
#
# 退出码：0 全部通过；1 有闸门不通过。

param(
    [string]$OutDir = '_lab\evidence',
    [string]$ImpExe = '',
    [switch]$SkipBootstrap
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $repo

if (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path $repo $OutDir }
$logDir = Join-Path $OutDir 'logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

function Get-Sha([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower()
}

# ---------------- 闸门定义 ----------------
# 每条：名字 / 脚本 / 额外参数 / 从输出里要抓的正则（key -> pattern）
$parityExtra = @()
if ($ImpExe) { $parityExtra = @('-ImpExe', $ImpExe) }

$gates = @(
    @{
        Key   = 'conformance'
        Name  = 'conformance 语言一致性用例'
        File  = 'conformance\run_native.ps1'
        Args  = @()
        Parse = @{ 通过 = 'pass\s+(\d+)\s*/\s*(\d+)' }
        Extra = @()
    },
    @{
        Key   = 'parity'
        Name  = '两套后端一致性（白名单闸门）'
        File  = 'tools\parity_probe.ps1'
        Args  = $parityExtra
        Parse = @{ 白名单在册 = '在册\s+(\d+)\s*条'; 本次差异 = '本次差异\s+(\d+)\s*条' }
        Extra = @('_lab\parity')
    },
    @{
        Key   = 'error_contract'
        Name  = '错误码契约（两侧逐条一致）'
        File  = 'tools\error_contract.ps1'
        Args  = @()
        Parse = @{ 两侧一致 = '两侧一致\s+(\d+)/(\d+)'; 自举符合 = '自举符合\s+(\d+)/(\d+)'; 原生符合 = '原生符合\s+(\d+)/(\d+)' }
        Extra = @('_lab\errcontract')
    },
    @{
        Key   = 'ast_parity'
        Name  = 'JSON AST 入口与源码入口等价'
        File  = 'tools\ast_parity.ps1'
        Args  = @()
        Parse = @{ 一致用例 = '逐字节一致：(\d+)/(\d+)' }
        Extra = @()
    },
    @{
        Key   = 'bootstrap'
        Name  = '自举固定点（G0 == G1 == G2 + 功能验证）'
        File  = 'tools\verify_bootstrap.ps1'
        Args  = @()
        Parse = @{ 固定点 = '([0-9A-F]{64})' }
        Extra = @()
        SkipIf = $SkipBootstrap
    },
    @{
        Key   = 'ledger'
        Name  = '代际账本（头对齐 / 回滚目标 / 只追加）'
        File  = 'tools\ledger_check.ps1'
        Args  = @()
        Parse = @{ 账本头 = '账本头 = 第\s+(\d+)\s+代'; 条目 = '([0-9]+) 条全部可核' }
        Extra = @()
    }
)

$results = @()
$t0 = Get-Date

foreach ($g in $gates) {
    if ($g.ContainsKey('SkipIf') -and $g.SkipIf) {
        $results += [pscustomobject]@{ Key = $g.Key; Name = $g.Name; 退出码 = '跳过'; 耗时秒 = 0; 判定 = '跳过'; 关键数字 = @{}; 日志 = '' }
        continue
    }
    $log = Join-Path $logDir ($g.Key + '.txt')
    Write-Host ("[闸门] {0} ..." -f $g.Name) -NoNewline
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $out = & pwsh -NoProfile -File (Join-Path $repo $g.File) @($g.Args) 2>&1 | Out-String
    $code = $LASTEXITCODE
    $sw.Stop()
    [IO.File]::WriteAllText($log, $out, (New-Object Text.UTF8Encoding($false)))

    $nums = [ordered]@{}
    foreach ($k in $g.Parse.Keys) {
        $m = [regex]::Match($out, $g.Parse[$k])
        if ($m.Success) {
            $nums[$k] = if ($m.Groups.Count -gt 2) { "$($m.Groups[1].Value)/$($m.Groups[2].Value)" } else { $m.Groups[1].Value }
        }
    }
    # 固定点脚本退出码 4 = 种子比源码旧（不算失败，但要写进报告）
    $verdict = if ($code -eq 0) { '通过' } elseif ($code -eq 4 -and $g.Key -eq 'bootstrap') { '通过（种子偏旧）' } else { '不通过' }
    Write-Host (" {0}（{1:N1}s，exit {2}）" -f $verdict, $sw.Elapsed.TotalSeconds, $code)

    $results += [pscustomobject]@{
        Key = $g.Key; Name = $g.Name; 退出码 = $code; 耗时秒 = [Math]::Round($sw.Elapsed.TotalSeconds, 1)
        判定 = $verdict; 关键数字 = $nums; 日志 = $log.Substring($repo.Length + 1)
    }
}

# ---------------- 哈希清单 ----------------
$impPath = if ($ImpExe) { $ImpExe } else { 'imporc_core\build\imp.exe' }
$artifacts = [ordered]@{}
foreach ($p in @(
    $impPath,
    'imporc_core\build32\imp.exe',
    'impor\imporc.exe',
    'bootstrap\imporc.impor',
    'bootstrap\imporc_prev.exe',
    '_lab\parity\parity64.csv',
    '_lab\parity\parity32.csv',
    '_lab\errcontract\error_contract.csv',
    'docs\release-ledger.json',
    'VERSION'
)) {
    $full = if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p }
    if (Test-Path -LiteralPath $full) {
        $artifacts[$p] = [ordered]@{
            sha256 = Get-Sha $full
            bytes  = (Get-Item -LiteralPath $full).Length
            修改时间 = (Get-Item -LiteralPath $full).LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
        }
    }
}

# ---------------- 环境与来源 ----------------
$commit = (& git rev-parse HEAD 2>$null | Out-String).Trim()
if (-not $commit) { $commit = '（不是 git 工作区）' }
$commitShort = if ($commit.Length -gt 12) { $commit.Substring(0, 12) } else { $commit }
$dirty  = @(& git status --porcelain=v1 2>$null | Where-Object { $_ -notmatch '^\?\?' }).Count
$version = if (Test-Path -LiteralPath 'VERSION') { (Get-Content -LiteralPath 'VERSION' -Raw).Trim() } else { '' }
$os = "{0} {1}" -f [Environment]::OSVersion.VersionString, $env:PROCESSOR_ARCHITECTURE
$pwshVer = $PSVersionTable.PSVersion.ToString()

$allPass = @($results | Where-Object { $_.判定 -like '不通过' }).Count -eq 0

$report = [ordered]@{
    生成时间 = (Get-Date).ToString('yyyy-MM-ddTHH:mm:ssK')
    总耗时秒 = [Math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
    判定 = if ($allPass) { '全部通过' } else { '有闸门不通过' }
    来源 = [ordered]@{ commit = $commit; 未提交改动 = $dirty; 版本 = $version }
    环境 = [ordered]@{ os = $os; pwsh = $pwshVer; 机器 = $env:COMPUTERNAME }
    闸门 = $results
    产物 = $artifacts
}

$jsonPath = Join-Path $OutDir 'report.json'
$report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $jsonPath -Encoding utf8

# ---------------- Markdown 一页纸 ----------------
$sb = New-Object Text.StringBuilder
function W($s) { [void]$sb.AppendLine($s) }

W '# Impor 可复现证据报告'
W ''
W ('- 生成时间：{0}' -f $report.生成时间)
W ('- 版本：`{0}`　commit：`{1}`　未提交改动：{2} 个文件' -f $version, $commitShort, $dirty)
W ('- 环境：{0}　PowerShell {1}　机器 {2}' -f $os, $pwshVer, $env:COMPUTERNAME)
W ('- 总耗时：{0} 秒' -f $report.总耗时秒)
W ('- **判定：{0}**' -f $report.判定)
W ''
W '## 闸门'
W ''
W '| 闸门 | 判定 | 退出码 | 耗时 | 关键数字 |'
W '|---|---|---|---|---|'
foreach ($r in $results) {
    $kv = ($r.关键数字.GetEnumerator() | ForEach-Object { "$($_.Key) $($_.Value)" }) -join '；'
    W ('| {0} | {1} | {2} | {3}s | {4} |' -f $r.Name, $r.判定, $r.退出码, $r.耗时秒, $kv)
}
W ''
W '## 产物哈希（SHA-256）'
W ''
W '| 文件 | 字节 | 修改时间 | SHA-256 |'
W '|---|---|---|---|'
foreach ($k in $artifacts.Keys) {
    W ('| `{0}` | {1:N0} | {2} | `{3}` |' -f $k, $artifacts[$k].bytes, $artifacts[$k].修改时间, $artifacts[$k].sha256)
}
W ''
W '## 这份报告不覆盖什么'
W ''
W '评审最怕的不是"没验"，是"以为验了"。以下都是**没有**被这几道闸门证明的：'
W ''
W '- Linux / macOS 上的构建与运行：本报告只证明当前这台机器上的 Windows 产物。'
W '- 网络类标准库（`std.http` 服务端、Modbus 客户端）：无真实对端，只在单测里覆盖协议编解码。'
W '- 非默认目标的构建产物：默认只验 64 位；32 位基线要显式 `-ImpExe imporc_core\build32\imp.exe` 再跑一遍。'
W '- 恶意输入的模糊测试：AST 入口的封闭集合与预算上限有正向用例，但没有跑长期 fuzz。'
W '- 第三方安全审计：本报告是自证，不是审计结论。'
W '- 内存安全：核心是 C，工具链层（tcc/zig）不带 ASan，本报告不含内存检查结果。'
W ''
W '## 怎么自己复核'
W ''
W '```powershell'
W '# 在本仓库根目录'
W 'pwsh -File tools\verify_all.ps1'
W '# 只验 32 位基线：'
W 'pwsh -File tools\verify_all.ps1 -ImpExe imporc_core\build32\imp.exe -OutDir _lab\evidence32'
W '```'
W ''
W '每个闸门的原始输出在 `logs\` 下，文件与上面这张表一一对应；报告里的每个哈希都可以用'
W '`Get-FileHash -Algorithm SHA256` 重算。'
W ''
W ('_由 `tools\verify_all.ps1` 自动生成。闸门红了这份报告就是红的，不会替它说好话。_')

$mdPath = Join-Path $OutDir 'report.md'
[IO.File]::WriteAllText($mdPath, $sb.ToString(), (New-Object Text.UTF8Encoding($false)))

Write-Host ''
$results | Format-Table -AutoSize -Property Name, 判定, 退出码, 耗时秒 | Out-String -Width 200 | Write-Host
Write-Host ("JSON: {0}" -f $jsonPath)
Write-Host ("MD:   {0}" -f $mdPath)
$ran = @($results | Where-Object { $_.退出码 -ne '跳过' }).Count
$skipped = $results.Count - $ran
if ($allPass) {
    $tail = if ($skipped -gt 0) { "（$ran 道闸门通过，$skipped 道按参数跳过）" } else { "（$($results.Count) 道闸门）" }
    Write-Host ("判定：全部通过$tail") -ForegroundColor Green
    exit 0
} else {
    Write-Host "判定：有闸门不通过，见上表" -ForegroundColor Red
    exit 1
}
