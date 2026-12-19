# tests/httpdbin_bytes/run.ps1 —— 二进制出站通道（hb.buf_resp + nb.send_buf）实测
#
# 跑法（仓库根）：
#   pwsh -NoProfile -File tests\httpdbin_bytes\run.ps1
#
# 断言四件事：
#   1. 服务在 imp.exe 上起来，/healthz 200
#   2. 40 字节（开头就是 00 00 00）逐字节相等 —— cstr 通道会只回 3 字节
#   3. 256 KB 逐字节 SHA-256 相等 —— 大包不截断、不截尾
#   4. /admin/stop 后进程退出码 0
#
# 期望值在客户端自己算（0..255 循环），不读服务端任何输出，避免自证。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root

$imp = Join-Path $root 'imporc_core\build\imp.exe'
if (-not (Test-Path $imp)) { throw "找不到 imp.exe：$imp" }
$port = 18234
$base = "http://127.0.0.1:$port"
$out = Join-Path $env:TEMP 'httpdbin_bytes.out'
$err = Join-Path $env:TEMP 'httpdbin_bytes.err'
Remove-Item $out, $err -Force -ErrorAction SilentlyContinue

$fail = 0
function Say($ok, $msg) { if ($ok) { "  [通过] $msg" } else { "  [失败] $msg"; $script:fail++ } }

# 期望字节流：i % 256
function Expected([int]$n) {
    $b = New-Object byte[] $n
    for ($i = 0; $i -lt $n; $i++) { $b[$i] = [byte]($i % 256) }
    return $b
}
function ShaOf([byte[]]$b) { [BitConverter]::ToString([Security.Cryptography.SHA256]::HashData($b)).Replace('-', '').ToLower() }

$p = Start-Process -FilePath $imp -ArgumentList '"tests/httpdbin_bytes/server.impor"' -WorkingDirectory $root `
    -NoNewWindow -PassThru -RedirectStandardOutput $out -RedirectStandardError $err

try {
    $up = $false
    for ($i = 0; $i -lt 40; $i++) {
        if ($p.HasExited) { break }
        try { $null = Invoke-WebRequest "$base/healthz" -TimeoutSec 2 -UseBasicParsing; $up = $true; break } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $up) {
        Say $false "服务没起来（exit=$($p.HasExited)）"
        throw '起不来'
    }
    Say $true "服务起来了 $base"

    $tiny = (Invoke-WebRequest "$base/bin/tiny" -TimeoutSec 10 -UseBasicParsing).RawContentStream.ToArray()
    $expTiny = Expected 40
    Say ($tiny.Length -eq 40 -and (ShaOf $tiny) -eq (ShaOf $expTiny)) "40 字节含前导 NUL 逐字节相等（回 $($tiny.Length) 字节）"

    $big = (Invoke-WebRequest "$base/bin/big" -TimeoutSec 30 -UseBasicParsing).RawContentStream.ToArray()
    $expBig = Expected 262144
    Say ($big.Length -eq 262144 -and (ShaOf $big) -eq (ShaOf $expBig)) "256 KB SHA-256 一致（回 $($big.Length) 字节）"

    $null = Invoke-WebRequest "$base/admin/stop" -Method Post -Body '{}' -TimeoutSec 8 -UseBasicParsing
    $gone = $false
    for ($i = 0; $i -lt 30; $i++) { if ($p.HasExited) { $gone = $true; break }; Start-Sleep -Milliseconds 100 }
    Say ($gone -and $p.ExitCode -eq 0) "进程退出 code=$(if ($p.HasExited) { $p.ExitCode } else { '未退出' })"
}
catch { Say $false ("中断：" + $_.Exception.Message) }
finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    if ($fail -gt 0) {
        "--- stdout ---"; Get-Content $out -ErrorAction SilentlyContinue
        "--- stderr ---"; Get-Content $err -ErrorAction SilentlyContinue
    }
    ""
    if ($fail -eq 0) { "全部通过（4/4）。" } else { "$fail 项失败。" }
    exit $fail
}
