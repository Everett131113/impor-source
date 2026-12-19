# tools/registry_vm_smoke.ps1 —— Impor 自写的包源（apps/impor_registry/server.impor）在 imp.exe 上的实测
#
# 跑法（仓库根）：
#   pwsh -NoProfile -File tools\registry_vm_smoke.ps1
#
# 和 registry_smoke.ps1 的分工：那一份验的是 Python 版服务端 + pkg 客户端协议；
# 这一份只验「纯 Impor 写的那份服务端在自举 VM 上能不能真的收发」，所以不碰 pkg，
# 直接用 HTTP 打协议面。工作目录放在临时目录，仓库的 _store 不会被写脏。
#
# 断言的八件事：
#   1. /healthz → 200 且 ok=true
#   2. 空源 /index.json → 404 且带 error/fix（设计行为，不是崩）
#   3. / → 200 HTML
#   4. PUT /demo_hello-0.1.0.zip → 200
#   5. PUT /index.json → 200
#   6. GET /index.json → 200 且内容与刚 PUT 的完全一致
#   7. GET /demo_hello-0.1.0.zip → 200 且 SHA-256 与源文件一致（二进制过 HTTP 的硬指标）
#   8. POST /admin/stop → 200 且进程 3 秒内退出、退出码 0

param(
    [string]$ImpExe = '',
    [int]$Port = 18211
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not $ImpExe) { $ImpExe = Join-Path $root 'imporc_core\build\imp.exe' }
if (-not (Test-Path $ImpExe)) { throw "找不到 imp.exe：$ImpExe（先 cd imporc_core; .\build.ps1 -NoTest）" }

$tmp = Join-Path $env:TEMP ("impor-reg-vm-" + [Guid]::NewGuid().ToString('N'))
$store = Join-Path $tmp '_store'
$liveDir = Join-Path $tmp 'apps\impor_registry\_live'
$logDir = Join-Path $tmp 'logs'
foreach ($d in @($tmp, $store, $liveDir, $logDir)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }

# server.impor 里 CFG_FILE 是相对路径，工作目录定在这里 → store/_live 全落在临时目录
$cfgDir = Join-Path $tmp 'apps\impor_registry'
$cfg = @{
    port      = $Port
    root      = ($store -replace '\\', '/')
    token     = ''
    max_conns = 8
    cap       = 1048576   # 300 KB 的包要过，64 KB 的老默认值会先撞 413
    idle_ms   = 5000
    sleep_ms  = 1
    cors      = $true
    logfile   = (($logDir + '\access.log') -replace '\\', '/')
    stopfile  = (($liveDir + '\stop') -replace '\\', '/')
}
[IO.File]::WriteAllText((Join-Path $cfgDir 'config.json'), ($cfg | ConvertTo-Json -Depth 4),
    (New-Object Text.UTF8Encoding($false)))

$fail = 0
# VM 的 import 解析用的是相对 dirs[]（""/"impor/std/"/"lib/std/"…），工作目录在临时目录时
# 就找不到 std。这里用 junction 把仓库的 impor / lib 挂进临时目录，既让 import 能解析，
# 又不把 _store 写回仓库。junction 不需要管理员权限（symlink 才需要）。
# 还必须有 .impor\ffi_allow.json：FFI 白名单是按工作目录找的，缺了它 httpdbin 调
# kernel32 会被 E1099 拒掉（报"服务起来了"之后立刻崩，很容易误判成网络问题）。
foreach ($name in @('impor', 'lib', '.impor')) {
    $src = Join-Path $root $name
    $dst = Join-Path $tmp $name
    if ((Test-Path -LiteralPath $src) -and -not (Test-Path -LiteralPath $dst)) {
        New-Item -ItemType Junction -Path $dst -Target $src | Out-Null
    }
}
function Say($ok, $msg) {
    if ($ok) { "  [通过] $msg" } else { "  [失败] $msg"; $script:fail++ }
}
function GetText($url) {
    (Invoke-WebRequest -Uri $url -TimeoutSec 8 -UseBasicParsing)
}

$out = Join-Path $tmp 'stdout.txt'
$err = Join-Path $tmp 'stderr.txt'
$srv = Join-Path $root 'apps\impor_registry\server.impor'
# 路径里有空格（"Impor 5.17.0"）和中文，Start-Process 不做引号处理，必须自己包一层，
# 否则脚本路径会被拆成两段，imp.exe 只看到 "...\Impor" → 打不开文件。
$p = Start-Process -FilePath $ImpExe -ArgumentList ('"' + $srv + '"') -WorkingDirectory $tmp -NoNewWindow -PassThru `
    -RedirectStandardOutput $out -RedirectStandardError $err

try {
    # 等端口起来（最多 8 秒），同时按住"进程已经死了"这种情况
    $base = "http://127.0.0.1:$Port"
    $up = $false
    for ($i = 0; $i -lt 40; $i++) {
        if ($p.HasExited) { break }
        try { $null = GetText "$base/healthz"; $up = $true; break } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $up) {
        Say $false "服务没起来（进程退出=$($p.HasExited)，退出码=$(if ($p.HasExited) { $p.ExitCode } else { '未退出' })）"
        "--- stdout ---"; Get-Content $out -ErrorAction SilentlyContinue
        "--- stderr ---"; Get-Content $err -ErrorAction SilentlyContinue
        throw '起不来，后面的断言没有意义'
    }
    Say $true "服务起来了：$base"

    # 1
    $h = GetText "$base/healthz"
    Say ($h.StatusCode -eq 200 -and $h.Content -match '"ok"\s*:\s*true') "healthz 200 && ok=true  （$($h.Content)）"

    # 2
    $code = 0; $body = ''
    try { $r = GetText "$base/index.json"; $code = $r.StatusCode; $body = $r.Content }
    catch {
        # pwsh 7 抛的是 HttpResponseMessage，没有 GetResponseStream()（5.1 才有）；
        # 响应体只能从 ErrorDetails.Message 拿。
        $code = [int]$_.Exception.Response.StatusCode
        $body = [string]$_.ErrorDetails.Message
    }
    Say ($code -eq 404 -and $body -match 'error') "空源 index.json 404 且带 error 字段（$code）"

    # 3
    $page = GetText "$base/"
    Say ($page.StatusCode -eq 200 -and $page.Content -match 'Impor') "/ 返回 HTML（$($page.Content.Length) 字节）"

    # 造一个真实的包归档（zip 里必然有 NUL，正好验二进制过 HTTP）
    # 里面刻意塞 300 KB 随机字节：小 zip 有可能撞大运不含 NUL，证明不了
    # "send 走 cstr 会在第一个 NUL 截断" 这条是不是真的被绕过了。
    $zipp = Join-Path $tmp 'demo_hello-0.1.0.zip'
    $stage = Join-Path $tmp 'stage\demo_hello'
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    [IO.File]::WriteAllText((Join-Path $stage 'demo_hello.impor'),
        "def greet(name)`n{`n    return `"ni hao, `" + name`n}`n", (New-Object Text.UTF8Encoding($false)))
    $blob = New-Object byte[] (300 * 1024)
    (New-Object Random 20261219).NextBytes($blob)
    $blob[0] = 0; $blob[1] = 0; $blob[2] = 0      # 头三个字节就是 NUL，先撞一次
    [IO.File]::WriteAllBytes((Join-Path $stage 'payload.bin'), $blob)
    Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipp -Force
    $srcSha = (Get-FileHash $zipp -Algorithm SHA256).Hash.ToLower()
    $zipBytes = [IO.File]::ReadAllBytes($zipp)
    Say ($srcSha.Length -eq 64) "造包完成 $([IO.Path]::GetFileName($zipp)) $($zipBytes.Length) 字节 sha=$($srcSha.Substring(0,16))…"

    # 4
    $r4 = Invoke-WebRequest -Uri "$base/demo_hello-0.1.0.zip" -Method Put -Body $zipBytes -ContentType 'application/zip' -TimeoutSec 15 -UseBasicParsing
    Say ($r4.StatusCode -eq 200) "PUT 包归档 200（$($r4.Content)）"

    # 5
    $idxObj = @{ packages = @{ demo_hello = @{ '0.1.0' = @{ url = 'demo_hello-0.1.0.zip'; sha256 = $srcSha } } } }
    $idxText = $idxObj | ConvertTo-Json -Depth 6 -Compress
    $idxBytes = [Text.Encoding]::UTF8.GetBytes($idxText)
    $r5 = Invoke-WebRequest -Uri "$base/index.json" -Method Put -Body $idxBytes -ContentType 'application/json' -TimeoutSec 15 -UseBasicParsing
    Say ($r5.StatusCode -eq 200) "PUT index.json 200（$($r5.Content)）"

    # 6
    $r6 = GetText "$base/index.json"
    $got = $r6.Content.Trim()
    Say ($r6.StatusCode -eq 200 -and $got -eq $idxText) "GET index.json 与 PUT 内容逐字节一致（$($got.Length) 字节）"

    # 7 —— 二进制往返（#49 的核心指标）
    $r7 = Invoke-WebRequest -Uri "$base/demo_hello-0.1.0.zip" -TimeoutSec 20 -UseBasicParsing
    $dst = Join-Path $tmp 'back.zip'
    [IO.File]::WriteAllBytes($dst, $r7.Content)
    $dstSha = (Get-FileHash $dst -Algorithm SHA256).Hash.ToLower()
    $dstLen = (Get-Item $dst).Length
    Say ($dstSha -eq $srcSha) "GET 包归档 SHA-256 一致（源 $($zipBytes.Length) → 回 $dstLen 字节）"

    # 8
    $r8 = Invoke-WebRequest -Uri "$base/admin/stop" -Method Post -Body '{}' -TimeoutSec 8 -UseBasicParsing
    Say ($r8.StatusCode -eq 200) "POST /admin/stop 200"
    $gone = $false
    for ($i = 0; $i -lt 30; $i++) { if ($p.HasExited) { $gone = $true; break }; Start-Sleep -Milliseconds 100 }
    Say ($gone -and $p.ExitCode -eq 0) "进程退出 code=$(if ($p.HasExited) { $p.ExitCode } else { '未退出' })"
}
catch {
    # 任何一条断言里抛异常都必须记成失败 —— 否则 finally 只看 $fail 会报"全部通过"，
    # 实测就是这么把 2/8 报成 8/8 的。
    Say $false ("脚本中断在第 " + $_.InvocationInfo.ScriptLineNumber + " 行：" + $_.Exception.Message)
}
finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    $so = Get-Content $out -ErrorAction SilentlyContinue
    $se = Get-Content $err -ErrorAction SilentlyContinue
    if ($fail -gt 0) {
        "--- stdout ---"; $so
        "--- stderr ---"; $se
        "--- access.log ---"
        Get-Content (Join-Path $logDir 'access.log') -ErrorAction SilentlyContinue | Select-Object -Last 20
    } else {
        "--- 服务端输出 ---"; $so
        if ($se) { "--- stderr ---"; $se }
    }
    ""
    if ($fail -eq 0) { "全部通过（8/8）。" } else { "$fail 项失败。" }
    exit $fail
}
