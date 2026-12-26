# apps/backend_zero/bench.ps1 —— 零依赖后端压测（客户端换成 Impor 原生程序）
#
#   pwsh -NoProfile -File bench.ps1                 # 两种模式都跑
#   pwsh -NoProfile -File bench.ps1 -Mode ev        # 只跑事件循环
#   pwsh -NoProfile -File bench.ps1 -Mode blocking  # 只跑阻塞式
#   pwsh -NoProfile -File bench.ps1 -Repeat 5       # 每组重复次数（取范围，别信单次）
#   pwsh -NoProfile -File bench.ps1 -Path /api/stats # 量"走路由"的主路径（默认 /healthz 走内建，不进路由）
#
# 为什么客户端换成 benchcli.exe：PowerShell 的 TcpClient 自己就要吃掉相当一部分时间，
# 串行 300 请求时客户端和服务端的成本混在一起，量不出服务端上限。benchcli.exe 是
# Impor 自己写的（同一套 ffi 直调 ws2_32），客户端固定成本压到最低。
#
# 四组测试：
#   1) 串行 keep-alive —— benchcli 一问一答
#   2) 流水线 —— benchcli 一口气发完再收
#   3) 并发突发 —— 这里仍用 .NET 连接（要同时开 N 条连接，测的是接并发的能力）
#   4) 空闲连接干扰 —— 挂一条只连不发的连接，再测 10 个正常请求
param(
    [string]$Mode = 'both',
    [int]$Port = 8098,
    [int]$Serial = 600,
    [int]$PipeN = 100,
    [int[]]$Burst = @(8, 24, 48, 96, 192),
    [int]$Repeat = 3,
    [string]$Path = '/healthz'
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = Join-Path $here 'server.exe'
$cli = Join-Path $here 'benchcli.exe'
if (-not (Test-Path -LiteralPath $exe)) { Write-Output "缺少 server.exe，请先编译"; exit 1 }
if (-not (Test-Path -LiteralPath $cli)) { Write-Output "缺少 benchcli.exe，请先编译 benchcli.impor"; exit 1 }

function Log($m) { Write-Output $m }

$reqKa = [Text.Encoding]::ASCII.GetBytes("GET /healthz HTTP/1.1`r`nHost: 127.0.0.1`r`nConnection: keep-alive`r`n`r`n")
$reqCl = [Text.Encoding]::ASCII.GetBytes("GET /healthz HTTP/1.1`r`nHost: 127.0.0.1`r`nConnection: close`r`n`r`n")

function ReadResp($c) {
    $s = $c.GetStream()
    $buf = New-Object byte[] 65536
    $ms = New-Object System.IO.MemoryStream
    $need = -1
    while ($true) {
        try { $n = $s.Read($buf, 0, $buf.Length) } catch { break }
        if ($n -le 0) { break }
        $ms.Write($buf, 0, $n)
        if ($need -lt 0 -and $ms.Length -ge 4) {
            $a = $ms.ToArray()
            for ($i = 0; $i -le $a.Length - 4; $i++) {
                if ($a[$i] -eq 13 -and $a[$i+1] -eq 10 -and $a[$i+2] -eq 13 -and $a[$i+3] -eq 10) {
                    $h = [Text.Encoding]::ASCII.GetString($a, 0, $i + 4)
                    if ($h -match '(?i)content-length:\s*(\d+)') { $need = $i + 4 + [int]$Matches[1] } else { $need = $i + 4 }
                    break
                }
            }
        }
        if ($need -ge 0 -and $ms.Length -ge $need) { break }
    }
    return $ms.Length
}

function Clear-Port {
    Get-Process -Name server -ErrorAction SilentlyContinue | ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
    $owners = Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique
    foreach ($o in $owners) { if ($o -gt 4) { Stop-Process -Id $o -Force -ErrorAction SilentlyContinue } }
    Start-Sleep -Milliseconds 700
}

# 起服务端：所有参数显式给，避免"上一轮的默认值"混进来
function Start-Srv([string]$M, [int]$AccessLog) {
    $env:IMPOR_MODE = $M
    $env:IMPOR_PORT = "$Port"
    $env:IMPOR_DATA = (Join-Path $env:TEMP ("impor_bench_" + $M))
    $env:IMPOR_SECRET = 'bench'
    $env:IMPOR_RATE = '1000000'
    $env:IMPOR_LOG = "$AccessLog"
    if (Test-Path -LiteralPath $env:IMPOR_DATA) { Remove-Item -LiteralPath $env:IMPOR_DATA -Recurse -Force }
    $tag = $M + "_log" + $AccessLog
    $o = Join-Path $env:TEMP ("bench_" + $tag + ".out")
    $e = Join-Path $env:TEMP ("bench_" + $tag + ".err")
    $p = Start-Process -FilePath $exe -WorkingDirectory $here -PassThru -RedirectStandardOutput $o -RedirectStandardError $e
    Start-Sleep -Milliseconds 900
    if ($p.HasExited) {
        Log "  服务没起来：" 
        Get-Content -LiteralPath $e | Select-Object -First 5 | ForEach-Object { Log ("    " + $_) }
        return $null
    }
    return $p
}

# 跑一次 benchcli，解析 RESULT 行里的 ok / ms / rps
function Run-Bench([int]$N, [int]$Conn, [int]$Pipe, [int]$MaxPer) {
    $env:IMPOR_BENCH_HOST = '127.0.0.1'
    $env:IMPOR_BENCH_PORT = "$Port"
    $env:IMPOR_BENCH_PATH = $Path
    $env:IMPOR_BENCH_N = "$N"
    $env:IMPOR_BENCH_CONN = "$Conn"
    $env:IMPOR_BENCH_PIPE = "$Pipe"
    $env:IMPOR_BENCH_MAXPER = "$MaxPer"
    $env:IMPOR_BENCH_QUIET = '1'
    $line = & $cli 2>&1 | Where-Object { $_ -like 'RESULT*' } | Select-Object -Last 1
    if (-not $line) { return $null }
    $r = @{ ok = 0; fail = 0; ms = 0; rps = 0; conns = 0 }
    foreach ($kv in ($line -split ' ')) {
        $i = $kv.IndexOf('=')
        if ($i -gt 0) { $r[$kv.Substring(0, $i)] = $kv.Substring($i + 1) }
    }
    return $r
}

function Stat-Of($vals) {
    if ($vals.Count -eq 0) { return "n/a" }
    $s = ($vals | Sort-Object)
    $min = $s[0]; $max = $s[-1]
    $sum = 0; foreach ($v in $s) { $sum += $v }
    return ([math]::Round($sum / $s.Count, 1).ToString() + "（" + $min + "～" + $max + "）")
}

function Run-Mode([string]$M) {
    Log ""
    Log ("== 模式 " + $M + "，路径 " + $Path + " ==")

    # --- 串行 keep-alive，访问日志关掉（性能口径）---
    Clear-Port
    $p = Start-Srv $M 0
    if ($null -eq $p) { return }
    Get-Content -LiteralPath (Join-Path $env:TEMP ("bench_" + $M + "_log0.out")) | Select-Object -Last 1 | ForEach-Object { Log ("  " + $_) }

    $rpss = @(); $oks = @()
    for ($i = 0; $i -lt $Repeat; $i++) {
        $r = Run-Bench $Serial 1 0 100
        if ($r) { $rpss += [int]$r.rps; $oks += [int]$r.ok }
    }
    Log ("  串行 keep-alive " + $Serial + " 请求，3 次平均请求/秒：" + (Stat-Of $rpss) + "；成功数：" + (($oks | Sort-Object -Unique) -join '/'))

    # --- 流水线 ---
    $rpsp = @(); $okp = @()
    for ($i = 0; $i -lt $Repeat; $i++) {
        $r = Run-Bench $PipeN 1 1 100
        if ($r) { $rpsp += [int]$r.rps; $okp += [int]$r.ok }
    }
    Log ("  流水线 " + $PipeN + " 请求一口气发，请求/秒：" + (Stat-Of $rpsp) + "；成功数：" + (($okp | Sort-Object -Unique) -join '/'))

    # --- 并发突发（要同时开多条连接，仍用 .NET）---
    $rows = @()
    foreach ($C in $Burst) {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $cl = @()
        try {
            for ($i = 0; $i -lt $C; $i++) { $x = [Net.Sockets.TcpClient]::new('127.0.0.1', $Port); $x.NoDelay = $true; $x.GetStream().ReadTimeout = 20000; $cl += $x }
        } catch {
            Log ("  并发 " + $C + "：建连失败（" + $_.Exception.InnerException.Message + "）")
        }
        foreach ($x in $cl) { try { $q = $x.GetStream(); $q.Write($reqCl, 0, $reqCl.Length); $q.Flush() } catch { } }
        $okc = 0
        foreach ($x in $cl) { try { if ((ReadResp $x) -gt 0) { $okc++ } } catch { } }
        $sw.Stop()
        $d = [math]::Max(1, $sw.Elapsed.TotalMilliseconds)
        $rows += [pscustomobject]@{ 并发 = $C; 成功 = $okc; 失败 = ($cl.Count - $okc); 耗时ms = [math]::Round($d); 请求每秒 = [math]::Round($okc * 1000 / $d, 1) }
        foreach ($x in $cl) { try { $x.Close() } catch { } }
        if ($p.HasExited) { Log ("  服务在并发 " + $C + " 时退出！"); break }
    }
    Log ($rows | Format-Table -AutoSize | Out-String)

    # --- 空闲连接干扰 ---
    $idle = [Net.Sockets.TcpClient]::new('127.0.0.1', $Port); $idle.NoDelay = $true
    Start-Sleep -Milliseconds 300
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $c2 = [Net.Sockets.TcpClient]::new('127.0.0.1', $Port); $c2.NoDelay = $true
    $c2.GetStream().ReadTimeout = 25000
    $s2 = $c2.GetStream()
    $ok2 = 0; $n = 10
    for ($i = 0; $i -lt $n; $i++) {
        try { $s2.Write($reqKa, 0, $reqKa.Length); $s2.Flush() } catch { break }
        if ((ReadResp $c2) -gt 0) { $ok2++ } else { break }
    }
    $sw.Stop()
    Log ("  空闲连接干扰：挂 1 条不发请求的连接后，正常 " + $n + " 请求成功 " + $ok2 + "，用时 " + [math]::Round($sw.Elapsed.TotalMilliseconds) + " ms")
    try { $idle.Close(); $c2.Close() } catch { }

    Log ("  服务存活=" + (-not $p.HasExited))
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 400

    # --- 访问日志的代价：同一台机器、同一份代码，只把 IMPOR_LOG 换成 1 ---
    Clear-Port
    $p2 = Start-Srv $M 1
    if ($null -ne $p2) {
        $rl = @()
        for ($i = 0; $i -lt $Repeat; $i++) {
            $r = Run-Bench $Serial 1 0 100
            if ($r) { $rl += [int]$r.rps }
        }
        Log ("  串行同上但开访问日志，请求/秒：" + (Stat-Of $rl))
        if (-not $p2.HasExited) { Stop-Process -Id $p2.Id -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Milliseconds 300
    }
    Clear-Port
}

if ($Mode -eq 'both') { Run-Mode 'ev'; Run-Mode 'blocking' } else { Run-Mode $Mode }
Log "完成。"
