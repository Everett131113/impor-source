# tools/lsp_diag_parity.ps1 —— 编辑器诊断与命令行诊断必须逐条一致
#
# 为什么要有这道闸门（2026-12-19）：
#   改之前，同一个文件在编辑器里和 imp.exe 里说的不是一套话——LSP 用的是
#   front_core.h 容错解析自己写的中文（没有码、措辞不同），imp.exe 用的是
#   码表里的六段式。AI 在 IDE 里改代码时，等于拿到了一份更差的说明书。
#   现在 LSP 的语法错直接来自 imp_compile_set，这条闸门就是防止它再飘：
#   同一个文件，两边的码集合、行号集合必须相等。
#
# 用法：
#   pwsh -File tools\lsp_diag_parity.ps1              # 跑全部编译类用例
#   pwsh -File tools\lsp_diag_parity.ps1 -Limit 10    # 先跑 10 条看看
#
# 退出码：0 全一致；1 有不一致。

param(
    [int]$Limit = 0,
    [switch]$Verbose
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$lsp  = Join-Path $root 'launcher\impor_lsp.exe'
$imp  = Join-Path $root 'imporc_core\build\imp.exe'
if (-not (Test-Path -LiteralPath $lsp)) { throw "找不到 $lsp，先跑 imporc_core\build_lsp.ps1" }
if (-not (Test-Path -LiteralPath $imp)) { throw "找不到 $imp，先跑 imporc_core\build.ps1 -NoTest" }

$utf8 = [Text.UTF8Encoding]::new($false)
$dir  = Join-Path $root 'conformance\diag'
$tmp  = Join-Path $env:TEMP ('lsp_parity_' + [Guid]::NewGuid().ToString('N').Substring(0,6))
New-Item -ItemType Directory -Force $tmp | Out-Null

$cases = @()
foreach ($f in Get-ChildItem -LiteralPath $dir -Filter *.json | Sort-Object Name) {
    foreach ($c in ([IO.File]::ReadAllText($f.FullName, $utf8) | ConvertFrom-Json)) {
        # 运行期错误在编辑器里不会出现（没执行），只比编译类
        if (-not $c.expect.runtime) { $cases += $c }
    }
}
if ($Limit -gt 0) { $cases = $cases | Select-Object -First $Limit }

function Frame([string]$json) {
    $b = $utf8.GetBytes($json)
    "Content-Length: $($b.Length)`r`n`r`n$json"
}

# 从一个进程的 stdout 里抠出所有 publishDiagnostics 的 diagnostics 数组
function Get-LspDiags([string]$uri, [string]$text) {
    $uriJson = $uri -replace '\\','\\'
    $textJson = ($text -replace '\\','\\' -replace '"','\"' -replace "`r",'\r' -replace "`n",'\n' -replace "`t",'\t')
    $msgs = @(
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":null,"rootUri":null,"capabilities":{}}}',
        '{"jsonrpc":"2.0","method":"initialized","params":{}}',
        ('{"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"' + $uriJson + '","languageId":"impor","version":1,"text":"' + $textJson + '"}}}'),
        '{"jsonrpc":"2.0","id":2,"method":"shutdown","params":null}',
        '{"jsonrpc":"2.0","method":"exit","params":null}'
    )
    $psi = [Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $lsp
    $psi.WorkingDirectory = $root
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.UseShellExecute = $false
    $psi.StandardOutputEncoding = $utf8
    $psi.StandardErrorEncoding = $utf8
    $p = [Diagnostics.Process]::Start($psi)
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    foreach ($m in $msgs) { $p.StandardInput.Write((Frame $m)); $p.StandardInput.Flush() }
    $p.StandardInput.Close()
    if (-not $p.WaitForExit(20000)) { $p.Kill(); $p.WaitForExit(3000) }
    $out = $outTask.Result
    $err = $errTask.Result
    # Content-Length 是**字节**数：中文消息按字符切会多读后面一个帧的头
    # （第一版就是这么坏的：Additional text encountered after finished reading JSON）
    $bytes = $utf8.GetBytes($out)
    $ascii = [Text.Encoding]::ASCII.GetString($bytes)
    $found = $null
    $idx = 0
    while ($true) {
        $h = $ascii.IndexOf('Content-Length:', $idx)
        if ($h -lt 0) { break }
        $eol = $ascii.IndexOf("`r`n`r`n", $h)
        if ($eol -lt 0) { break }
        $n = [int]$ascii.Substring($h + 15, $eol - $h - 15).Trim()
        $start = $eol + 4
        if ($start + $n -gt $bytes.Length) { break }
        $body = $utf8.GetString($bytes, $start, $n)
        $idx = $start + $n
        if ($body -like '*textDocument/publishDiagnostics*') { $found = $body }
    }
    if ($null -eq $found) { return @{ err = $err; diags = $null } }
    $j = $found | ConvertFrom-Json
    return @{ err = $err; diags = $j.params.diagnostics }
}

$pass = 0
$bad  = [System.Collections.ArrayList]::new()
foreach ($c in $cases) {
    $name = $c.name
    # 命令行侧：同一份源码写盘，取 --diag=json
    $srcFile = Join-Path $tmp ($name + '.impor')
    [IO.File]::WriteAllText($srcFile, $c.src, $utf8)
    $impOut = (& $imp --diag=json $srcFile 2>&1) -join "`n"
    $impCodes = @(); $impLines = @()
    try {
        $ij = $impOut | ConvertFrom-Json
        foreach ($it in $ij.items) { $impCodes += $it.code; $impLines += [int]$it.line }
    } catch { }

    $uri = 'file:///' + ($srcFile -replace '\\','/')
    $r = Get-LspDiags $uri $c.src
    if ($null -eq $r.diags) {
        [void]$bad.Add("$name : LSP 没有回 publishDiagnostics（stderr=$($r.err.Trim())）")
        continue
    }
    # 只比「错误」级：E3101（未使用变量）是 LSP 独有的提示，命令行编译器
    # 本来就不报它——拿它去和 imp.exe 比就是拿两件不同的事互相对账。
    $errDiags = @($r.diags | Where-Object { [int]$_.severity -eq 1 })
    $lspCodes = @($errDiags | ForEach-Object { $_.code } | Where-Object { $_ })
    $lspLines = @($errDiags | ForEach-Object { [int]$_.range.start.line + 1 })
    # 提示级不许冒充错误级：E3xxx 只能是 severity 2/3/4
    foreach ($d in $r.diags) {
        if ($d.code -like 'E3*' -and [int]$d.severity -eq 1) {
            [void]$bad.Add("$name : $($d.code) 被标成了错误级（应为提示）")
        }
    }

    $same = ($lspCodes.Count -eq $impCodes.Count) -and
            ((($lspCodes | Sort-Object) -join ',') -eq (($impCodes | Sort-Object) -join ',')) -and
            ((($lspLines | Sort-Object) -join ',') -eq (($impLines | Sort-Object) -join ','))
    if ($same) {
        $pass++
        if ($Verbose) { Write-Host ("  ok  $name -> " + ($impCodes -join ',')) -ForegroundColor DarkGray }
    } else {
        [void]$bad.Add(("{0} : LSP=[{1}]@{2}  命令行=[{3}]@{4}" -f $name,
            ($lspCodes -join ','), ($lspLines -join ','), ($impCodes -join ','), ($impLines -join ',')))
    }
}

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
Write-Host ""
Write-Host ("lsp parity pass $pass / " + $cases.Count) -ForegroundColor $(if ($bad.Count -eq 0) { 'Green' } else { 'Yellow' })
if ($bad.Count) {
    foreach ($b in $bad) { Write-Host "  fail $b" -ForegroundColor Red }
    exit 1
}
