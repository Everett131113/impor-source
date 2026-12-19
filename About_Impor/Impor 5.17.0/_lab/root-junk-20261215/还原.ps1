# 一键还原：把 2026-12-15 从根目录移出的实验文件搬回原位
$dest = $PSScriptRoot
$root = Split-Path -Parent (Split-Path -Parent $dest)
$rows = Import-Csv -LiteralPath (Join-Path $dest "清单.csv")
foreach ($r in $rows) {
    $src = Join-Path $dest $r.name
    if (Test-Path -LiteralPath $src) {
        Move-Item -LiteralPath $src -Destination (Join-Path $root $r.name) -Force
    }
}
Write-Output ("已还原 {0} 个文件到 {1}" -f $rows.Count, $root)
