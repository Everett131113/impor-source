# 撤销 2026-12-11 的整理
# 用法：右键 →「使用 PowerShell 运行」，或在 PowerShell 里执行本文件
# 作用：把整理时移动/改名过的文件、文件夹全部还原回原位（不会删除任何东西）

$ErrorActionPreference = 'Continue'
$lines = Get-Content -LiteralPath (Join-Path $PSScriptRoot '整理日志.csv') -Encoding utf8
[array]::Reverse($lines)
foreach ($line in $lines) {
    $p = $line -split "`t"
    if ($p.Count -lt 3 -or $p[0] -ne 'MOVE') { continue }
    $src = $p[1]
    $dst = $p[2]
    if ((Test-Path -LiteralPath $dst) -and -not (Test-Path -LiteralPath $src)) {
        Move-Item -LiteralPath $dst -Destination $src
        Write-Output ("还原: " + $src)
    }
}
Write-Output '撤销完成'