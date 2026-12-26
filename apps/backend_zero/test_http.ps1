# apps/backend_zero/test_http.ps1 —— 零依赖后端端到端实测
# 用法：pwsh -File test_http.ps1
# 结果只认实跑：每一项都是真开 TCP、真发 HTTP、真读响应。

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe  = Join-Path $here 'server.exe'
$data = Join-Path $env:TEMP 'impor_backend_zero_test'
$port = 8097

if (-not (Test-Path -LiteralPath $exe)) {
    Write-Host ("找不到 " + $exe + "，先编译：impor_native.exe build server.impor -o server.exe")
    exit 1
}
if (Test-Path -LiteralPath $data) { Remove-Item -LiteralPath $data -Recurse -Force }

$env:IMPOR_PORT = "$port"
$env:IMPOR_DATA = $data
$env:IMPOR_SECRET = 'test-secret-for-e2e'
$env:IMPOR_WORKERS = '1'

$proc = Start-Process -FilePath $exe -WorkingDirectory $here -PassThru `
        -RedirectStandardOutput (Join-Path $here 'server.out') `
        -RedirectStandardError  (Join-Path $here 'server.err')
Start-Sleep -Milliseconds 900
if ($proc.HasExited) {
    Write-Host "服务没起来，输出："
    Get-Content -LiteralPath (Join-Path $here 'server.err') -ErrorAction SilentlyContinue
    exit 1
}

function Http {
    param(
        [string]$Method = 'GET',
        [string]$Path,
        [string]$Body = '',
        [string]$Token = '',
        [string]$Connection = 'close'
    )
    $cli = New-Object System.Net.Sockets.TcpClient
    try {
        $cli.Connect('127.0.0.1', $port)
        $st = $cli.GetStream()
        $bodyBytes = [Text.Encoding]::UTF8.GetBytes($Body)
        $head = "$Method $Path HTTP/1.1`r`nHost: 127.0.0.1:$port`r`nContent-Type: application/json`r`nContent-Length: $($bodyBytes.Length)`r`nConnection: $Connection`r`n"
        if ($Token -ne '') { $head += "Authorization: Bearer $Token`r`n" }
        $head += "`r`n"
        $hb = [Text.Encoding]::UTF8.GetBytes($head)
        $st.Write($hb, 0, $hb.Length)
        if ($bodyBytes.Length -gt 0) { $st.Write($bodyBytes, 0, $bodyBytes.Length) }
        $st.Flush()
        $ms = New-Object System.IO.MemoryStream
        $buf = New-Object byte[] 8192
        $deadline = [DateTime]::UtcNow.AddSeconds(5)
        while ([DateTime]::UtcNow -lt $deadline) {
            if ($st.DataAvailable) {
                $n = $st.Read($buf, 0, $buf.Length)
                if ($n -le 0) { break }
                $ms.Write($buf, 0, $n)
            } elseif ($ms.Length -gt 0) { break } else { Start-Sleep -Milliseconds 15 }
        }
        $raw = [Text.Encoding]::UTF8.GetString($ms.ToArray())
        $status = 0
        if ($raw -match '^HTTP/1\.[01] (\d{3})') { $status = [int]$Matches[1] }
        $idx = $raw.IndexOf("`r`n`r`n")
        $bodyText = ''
        if ($idx -ge 0) { $bodyText = $raw.Substring($idx + 4) }
        return [pscustomobject]@{ Status = $status; Raw = $raw; Body = $bodyText }
    } finally { $cli.Close() }
}

$pass = 0; $fail = 0
function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail = '')
    if ($Ok) { $script:pass++; Write-Host ("  [通过] " + $Name + $(if ($Detail) { "  " + $Detail } else { "" })) }
    else     { $script:fail++; Write-Host ("  [失败] " + $Name + "  " + $Detail) }
}

Write-Host ("== 零依赖后端实测：http://127.0.0.1:" + $port + " ==")

# 1 首页跳转
$r = Http -Path '/'
Check '首页 302 跳静态页' ($r.Status -eq 302 -and $r.Raw -match '/static/index\.html') ("status=" + $r.Status)

# 2 静态文件
$r = Http -Path '/static/index.html'
Check '静态 index.html 可取' ($r.Status -eq 200 -and $r.Body.Contains('零依赖')) ("status=" + $r.Status + " 字节=" + [Text.Encoding]::UTF8.GetByteCount($r.Body))

# 3 healthz
$r = Http -Path '/healthz'
Check 'healthz 自检' ($r.Status -eq 200 -and $r.Body.Contains('"ok":true')) $r.Body.Trim()

# 4 注册
$r = Http -Method 'POST' -Path '/api/register' -Body '{"username":"everett","password":"impor123"}'
Check '注册新用户 201' ($r.Status -eq 201) $r.Body.Trim()

# 5 重名
$r = Http -Method 'POST' -Path '/api/register' -Body '{"username":"everett","password":"impor123"}'
Check '重名注册 409' ($r.Status -eq 409 -and $r.Body.Contains('user_exists')) ("status=" + $r.Status)

# 6 弱口令
$r = Http -Method 'POST' -Path '/api/register' -Body '{"username":"weakguy","password":"123"}'
Check '弱口令 422' ($r.Status -eq 422 -and $r.Body.Contains('weak_password')) ("status=" + $r.Status)

# 7 登录
$r = Http -Method 'POST' -Path '/api/login' -Body '{"username":"everett","password":"impor123"}'
$tok = ''
if ($r.Body -match '"token":"([^"]+)"') { $tok = $Matches[1] }
Check '登录拿到 token' ($r.Status -eq 200 -and $tok.Length -gt 40) ("token 长度=" + $tok.Length)

# 8 错口令
$r = Http -Method 'POST' -Path '/api/login' -Body '{"username":"everett","password":"wrong-pass"}'
Check '错口令 401' ($r.Status -eq 401) ("status=" + $r.Status)

# 9 未登录访问
$r = Http -Path '/api/me'
Check '无 token 访问 401' ($r.Status -eq 401 -and $r.Body.Contains('unauthorized')) ("status=" + $r.Status)

# 10 带 token
$r = Http -Path '/api/me' -Token $tok
Check '带 token 取到自己' ($r.Status -eq 200 -and $r.Body.Contains('everett')) $r.Body.Trim()

# 11 篡改 token
$r = Http -Path '/api/me' -Token ($tok.Substring(0, $tok.Length - 2) + 'xy')
Check '篡改 token 被拒' ($r.Status -eq 401) ("status=" + $r.Status)

# 12 新建笔记
$r = Http -Method 'POST' -Path '/api/notes' -Token $tok -Body '{"title":"第一条笔记","body":"零依赖后端跑起来了"}'
$noteId = 0
if ($r.Body -match '"id":(\d+)') { $noteId = [int]$Matches[1] }
Check '新建笔记 201' ($r.Status -eq 201 -and $noteId -gt 0) ("id=" + $noteId)

# 13 列表
$r = Http -Path '/api/notes?limit=10&offset=0' -Token $tok
Check '列表返回 1 条' ($r.Status -eq 200 -and $r.Body.Contains('"total":1')) ("总数字段=" + ($r.Body -match '"total":1'))

# 14 取单条
$r = Http -Path ("/api/notes/" + $noteId) -Token $tok
Check '按 id 取笔记' ($r.Status -eq 200 -and $r.Body.Contains('第一条笔记')) ("status=" + $r.Status)

# 15 修改
$r = Http -Method 'PUT' -Path ("/api/notes/" + $noteId) -Token $tok -Body '{"title":"改过的标题"}'
Check '修改后 _rev=2' ($r.Status -eq 200 -and $r.Body.Contains('"_rev":2')) ("status=" + $r.Status)

# 16 405
$r = Http -Method 'GET' -Path '/api/login'
Check 'GET 登录口 405 + Allow' ($r.Status -eq 405 -and $r.Raw -match 'Allow: POST') ("status=" + $r.Status)

# 17 404 统一信封
$r = Http -Path '/api/none'
Check '404 统一错误信封' ($r.Status -eq 404 -and $r.Body.Contains('request_id')) $r.Body.Trim()

# 18 删除后 404
$r = Http -Method 'DELETE' -Path ("/api/notes/" + $noteId) -Token $tok
$d1 = $r.Status
$r = Http -Path ("/api/notes/" + $noteId) -Token $tok
Check '删除 204 后取不到' ($d1 -eq 204 -and $r.Status -eq 404) ("删除=" + $d1 + " 再取=" + $r.Status)

# 19 metrics
$r = Http -Path '/metrics'
Check 'metrics 有计数' ($r.Status -eq 200 -and $r.Body.Contains('requests_total')) (($r.Body -split "`n") | Where-Object { $_ -like 'requests_total*' })

# 20 落盘 + 重启还在
$r = Http -Method 'POST' -Path '/api/notes' -Token $tok -Body '{"title":"重启后应该还在","body":"x"}'
$before = $r.Status
Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 400
$proc = Start-Process -FilePath $exe -WorkingDirectory $here -PassThru `
        -RedirectStandardOutput (Join-Path $here 'server.out') `
        -RedirectStandardError  (Join-Path $here 'server.err')
Start-Sleep -Milliseconds 900
$r2 = Http -Method 'POST' -Path '/api/login' -Body '{"username":"everett","password":"impor123"}'
$tok2 = ''
if ($r2.Body -match '"token":"([^"]+)"') { $tok2 = $Matches[1] }
$r = Http -Path '/api/notes' -Token $tok2
Check '重启后账号与笔记都在' ($before -eq 201 -and $r.Status -eq 200 -and $r.Body.Contains('重启后应该还在')) ("重启前写入=" + $before + " 重启后读取=" + $r.Status)

# 21 keep-alive：一条 TCP 上连发两次
$cli = New-Object System.Net.Sockets.TcpClient
try {
    $cli.Connect('127.0.0.1', $port)
    $st = $cli.GetStream()
    $req = "GET /healthz HTTP/1.1`r`nHost: x`r`n`r`nGET /healthz HTTP/1.1`r`nHost: x`r`nConnection: close`r`n`r`n"
    $b = [Text.Encoding]::ASCII.GetBytes($req)
    $st.Write($b, 0, $b.Length); $st.Flush()
    $ms = New-Object System.IO.MemoryStream
    $buf = New-Object byte[] 8192
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    # 注意：两个响应可能分成两段到（服务端逐条 send）。旧写法「收到第一段且当下无数据就退出」
    # 会偶发只数到 1 个 200，把正确的服务端判成失败。这里等到凑够 2 个或超时为止。
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($st.DataAvailable) { $n = $st.Read($buf, 0, $buf.Length); if ($n -le 0) { break }; $ms.Write($buf, 0, $n) }
        else {
            if (([regex]::Matches([Text.Encoding]::UTF8.GetString($ms.ToArray()), 'HTTP/1\.1 200')).Count -ge 2) { break }
            Start-Sleep -Milliseconds 10
        }
    }
    $raw = [Text.Encoding]::UTF8.GetString($ms.ToArray())
    $count = ([regex]::Matches($raw, 'HTTP/1\.1 200')).Count
    Check 'keep-alive 一条连接两次 200' ($count -eq 2) ("200 次数=" + $count)
} finally { $cli.Close() }

# 22 48 条同时在线（排队处理，不丢连接）
$clients = @()
$cok = 0; $cbad = 0
foreach ($i in 1..48) {
    try {
        $c = New-Object System.Net.Sockets.TcpClient
        $c.Connect('127.0.0.1', $port)
        $s = $c.GetStream()
        $b = [Text.Encoding]::ASCII.GetBytes("GET /healthz HTTP/1.1`r`nHost: x`r`nConnection: close`r`n`r`n")
        $s.Write($b, 0, $b.Length)
        $clients += @{ c = $c; s = $s }
    } catch { $cbad++ }
}
foreach ($it in $clients) {
    try {
        $buf = New-Object byte[] 512
        if ($it.s.Read($buf, 0, 512) -gt 0) { $cok++ } else { $cbad++ }
    } catch { $cbad++ }
}
foreach ($it in $clients) { $it.c.Close() }
Check '48 条并发连接全部应答' ($cok -eq 48 -and $cbad -eq 0) ("成功=" + $cok + " 失败=" + $cbad)

# 23 3000 个"走路由"的请求（这条是给 try/catch 那个堆损坏 bug 上的锁）
#
# 背景：2026-12-20 之前，_dispatch 里写的是 `try { return h(req) }`。Impor 5.17.0 里
# "try 块内 return 一个容器"会损坏堆，于是任何走路由的请求都在悄悄破坏内存 ——
# 一条 keep-alive 连接跑到 60~1100 个请求服务端就堆损坏退出（0xC0000374 / 0xC0000005）。
# 上面那些用例每个都只发一两个请求，全过也发现不了。这条一次灌 3000 个路由请求。
$rotOk = 0
$rotBad = 0
$one = "GET /api/stats HTTP/1.1`r`nHost: x`r`nConnection: keep-alive`r`n`r`n"
foreach ($k in 1..60) {
    if ($proc.HasExited) { break }
    try {
        $rc = New-Object System.Net.Sockets.TcpClient
        $rc.Connect('127.0.0.1', $port)
        $rs = $rc.GetStream()
        $sb = New-Object System.Text.StringBuilder
        foreach ($j in 1..50) { [void]$sb.Append($one) }
        $rb = [Text.Encoding]::ASCII.GetBytes($sb.ToString())
        $rs.Write($rb, 0, $rb.Length)
        $ms = New-Object System.IO.MemoryStream
        $buf = New-Object byte[] 65536
        $deadline = [DateTime]::UtcNow.AddSeconds(15)
        while ([DateTime]::UtcNow -lt $deadline) {
            if ($rs.DataAvailable) {
                $n = $rs.Read($buf, 0, $buf.Length)
                if ($n -le 0) { break }
                $ms.Write($buf, 0, $n)
            } else {
                $txt = [Text.Encoding]::UTF8.GetString($ms.ToArray())
                if (([regex]::Matches($txt, 'HTTP/1\.1 \d{3}')).Count -ge 50) { break }
                Start-Sleep -Milliseconds 5
            }
        }
        $txt = [Text.Encoding]::UTF8.GetString($ms.ToArray())
        $rotOk += ([regex]::Matches($txt, 'HTTP/1\.1 \d{3}')).Count
        $rc.Close()
    } catch {
        $rotBad++
        break
    }
}
Check '3000 个路由请求不把服务打崩' ($rotOk -eq 3000 -and $rotBad -eq 0 -and -not $proc.HasExited) ("应答=" + $rotOk + " 连接出错=" + $rotBad + " 进程还在=" + (-not $proc.HasExited))

Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("结果：通过 " + $pass + " 项，失败 " + $fail + " 项")
if ($fail -eq 0) { Write-Host "全部通过。" } else { Write-Host ("服务端错误日志：" ) ; Get-Content -LiteralPath (Join-Path $here 'server.err') -ErrorAction SilentlyContinue | Select-Object -Last 20 }
exit $fail
