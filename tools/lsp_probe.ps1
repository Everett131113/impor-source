# tools/lsp_probe.ps1 —— 手工喂 LSP 帧，验证 impor_lsp.exe 的协议层
# 用法：pwsh -NoProfile -File tools\lsp_probe.ps1
# 发 initialize / initialized / shutdown / exit 四帧，然后等 6 秒收 stdout。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$exe  = Join-Path $root 'launcher\impor_lsp.exe'
if (-not (Test-Path -LiteralPath $exe)) { "找不到 $exe，先编译它"; exit 1 }

function Frame([string]$json) {
    $bytes = [Text.Encoding]::UTF8.GetBytes($json)
    "Content-Length: $($bytes.Length)`r`n`r`n$json"
}

$psi = New-Object Diagnostics.ProcessStartInfo
$psi.FileName = $exe
$psi.WorkingDirectory = $root
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.UseShellExecute = $false
$psi.StandardOutputEncoding = [Text.Encoding]::UTF8
$psi.StandardErrorEncoding = [Text.Encoding]::UTF8
$p = [Diagnostics.Process]::Start($psi)

$outTask = $p.StandardOutput.ReadToEndAsync()
$errTask = $p.StandardError.ReadToEndAsync()

# 先单独测一个真实文件，验证 didOpen 触发的诊断回包
$target = Join-Path $root 'examples\c_abi\lib.impor'
$uri = 'file:///' + ($target -replace '\\','/')

$msgs = @(
    '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":null,"rootUri":null,"capabilities":{}}}',
    '{"jsonrpc":"2.0","method":"initialized","params":{}}',
    ('{"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"' + $uri + '","languageId":"impor","version":1,"text":""}}}'),
    '{"jsonrpc":"2.0","id":2,"method":"shutdown","params":null}',
    '{"jsonrpc":"2.0","method":"exit","params":null}'
)
foreach ($m in $msgs) {
    $p.StandardInput.Write((Frame $m))
    $p.StandardInput.Flush()
    Start-Sleep -Milliseconds 500
}
$p.StandardInput.Close()

if (-not $p.WaitForExit(20000)) {
    "超时没退出，强杀"
    $p.Kill()
    $p.WaitForExit(3000)
}
"=== STDOUT（原始帧） ==="
$outTask.Result
"=== STDERR ==="
$errTask.Result
"=== exit code: $($p.ExitCode) ==="