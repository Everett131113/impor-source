param([switch]$Check)

# 从 ai/spec/*.md 生成两个派生版本（内容只有一份来源：ai/spec/）：
#   ai/IMPOR-FOR-AI.md          全文：全部片段按文件名顺序拼接
#   ai/IMPOR-FOR-AI.compact.md  精简版：只拼带精简标记的部分
#   ai/spec/*.md                检索片段：每个文件就是一个主题块，可单独塞进上下文
#
# 精简标记（写在片段里，生成时会被剔除，不出现在任何产物中）：
#   <!--compact-->        该片段整篇进精简版
#   <!--compact:start-->  从下几行取到 <!--compact:end-->，只把这一段放进精简版
#
# 用法：.\build_spec.ps1            重新生成两个 .md
#       .\build_spec.ps1 -Check     只比对现有产物是否与 ai/spec/ 一致（不一致返回非 0）

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$specDir = Join-Path $here "spec"
$utf8 = New-Object System.Text.UTF8Encoding($false)
$M_ALL = '<!--compact-->'
$M_START = '<!--compact:start-->'
$M_END = '<!--compact:end-->'
$markers = @($M_ALL, $M_START, $M_END)

$files = Get-ChildItem -LiteralPath $specDir -Filter *.md | Sort-Object Name
if (-not $files) { throw "ai/spec/ 下没有片段文件" }

$full = New-Object System.Text.StringBuilder
$compact = New-Object System.Text.StringBuilder
[void]$compact.AppendLine("# Impor 写作手册 · 精简版")
[void]$compact.AppendLine("")
[void]$compact.AppendLine("> 与 IMPOR-FOR-AI.md 同源：由 ai/build_spec.ps1 从 ai/spec/ 拼接生成，不要手改。")
[void]$compact.AppendLine("")
$touched = 0

foreach ($f in $files) {
    $raw = [IO.File]::ReadAllText($f.FullName, $utf8)
    $whole = $raw.Contains($M_ALL)
    $cap = $false
    $used = $false
    foreach ($line in ($raw -split "`r?`n")) {
        if ($line -eq $M_ALL) { continue }
        if ($line -eq $M_START) { $cap = $true; continue }
        if ($line -eq $M_END) { $cap = $false; continue }
        [void]$full.Append($line).Append("`n")
        if ($whole -or $cap) {
            [void]$compact.Append($line).Append("`n")
            $used = $true
        }
    }
    [void]$full.Append("`n")
    if ($used) { [void]$compact.Append("`n"); $touched += 1 }
}

$fullPath = Join-Path $here "IMPOR-FOR-AI.md"
$compactPath = Join-Path $here "IMPOR-FOR-AI.compact.md"
$fullText = ($full.ToString() -replace "(`n){3,}", "`n`n").TrimEnd() + "`n"
$compactText = ($compact.ToString() -replace "(`n){3,}", "`n`n").TrimEnd() + "`n"

if ($Check) {
    $bad = 0
    foreach ($pair in @(@($fullPath, $fullText, "全文"), @($compactPath, $compactText, "精简版"))) {
        $path = $pair[0]; $want = $pair[1]; $label = $pair[2]
        $have = if (Test-Path -LiteralPath $path) { [IO.File]::ReadAllText($path, $utf8) } else { "" }
        if ($have -ne $want) {
            Write-Output ("[漂移] " + $label + " " + (Split-Path $path -Leaf) + " 与 ai/spec/ 不一致，跑一次 build_spec.ps1 重生成")
            $bad += 1
        }
    }
    if ($bad -eq 0) { Write-Output "一致：全文与精简版都能由 ai/spec/ 复原" }
    exit $bad
}

[IO.File]::WriteAllText($fullPath, $fullText, $utf8)
[IO.File]::WriteAllText($compactPath, $compactText, $utf8)
$fullLines = ($fullText -split "`n").Count
$compactLines = ($compactText -split "`n").Count
Write-Output ("片段 " + $files.Count + " 个（进精简版 " + $touched + " 个）")
Write-Output ("全文   IMPOR-FOR-AI.md         " + $fullLines + " 行")
Write-Output ("精简版 IMPOR-FOR-AI.compact.md " + $compactLines + " 行")