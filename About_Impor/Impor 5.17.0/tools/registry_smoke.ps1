# tools/registry_smoke.ps1 —— 包源全链路实测（目录源 + HTTP 源）
#
# 跑法（仓库根）：
#   pwsh -NoProfile -File tools\registry_smoke.ps1
#
# 验的四件事：
#   1. impor pkg publish 到「目录源」→ index.json 的 sha256 == 归档实际 sha256
#   2. 另一个工程从目录源 install → vendor 成功 → import 能跑（两后端同结果）
#   3. impor pkg publish 到「HTTP 源」（tools/registry_server.py）→ PUT 两条都 200
#   4. 另一个工程从 HTTP 源 install → 服务日志里有 GET index + GET zip → 能跑
#
# 为什么要 ProcessStartInfo 而不是 Start-Process：本机 python 指向沙箱运行时，
# Start-Process 拉起的子进程会被立刻回收（连接直接被拒）。ProcessStartInfo 直接
# CreateProcess 才活得下来。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$pythonOk = $true
try { & python -c "print(1)" | Out-Null } catch { $pythonOk = $false }
if (-not $pythonOk) { throw '找不到 python（跑 pkg 子命令需要）' }

$tmp = Join-Path $env:TEMP ("impor-reg-smoke-" + [Guid]::NewGuid().ToString('N'))
$src = Join-Path $tmp 'src'
$dstDir = Join-Path $tmp 'dst_dir'
$dstHttp = Join-Path $tmp 'dst_http'
$storeDir = Join-Path $tmp 'store_dir'
$storeHttp = Join-Path $tmp 'store_http'
foreach ($d in @($tmp, $src, $dstDir, $dstHttp, $storeDir, $storeHttp)) {
    New-Item -ItemType Directory -Force -Path $d | Out-Null
}

$env:PYTHONPATH = $root
$env:PYTHONIOENCODING = 'utf-8'
$fail = 0
function Say($ok, $msg) {
    if ($ok) { "  [通过] $msg" } else { "  [失败] $msg"; $script:fail++ }
}

# ---------- 造一个包 ----------
Push-Location $src
& python -m impor pkg init demo_hello *> $null
$pkg = Join-Path $src 'demo_hello'
$mod = @'
# demo_hello —— 验证「发布 → 索引 → 安装 → import」闭环的最小包
def greet(name) {
    return "你好，" + name
}

def add(a, b) {
    return a + b
}
'@
[IO.File]::WriteAllText((Join-Path $pkg 'demo_hello.impor'), ($mod -replace "\r\n", "`n"), (New-Object Text.UTF8Encoding($false)))
Pop-Location

# ---------- 链路一：目录源 ----------
'== 目录源 =='
Push-Location $pkg
& python -m impor pkg publish . --registry $storeDir 2>&1 | ForEach-Object { "    $_" }
Pop-Location
$zipDir = Join-Path $storeDir 'demo_hello-0.1.0.zip'
Say (Test-Path $zipDir) '目录源里生成了归档'
$idxDir = Get-Content (Join-Path $storeDir 'index.json') -Encoding utf8 | ConvertFrom-Json
$shaInIdx = $idxDir.packages.demo_hello.'0.1.0'.sha256
$shaReal = (Get-FileHash $zipDir -Algorithm SHA256).Hash.ToLower()
Say ($shaInIdx -eq $shaReal) "索引里的 sha256 与归档一致（$($shaReal.Substring(0,12))…）"

Push-Location $dstDir
& python -m impor pkg init app *> $null
Pop-Location
$use = @'
import demo_hello as dh
print(dh.greet("目录源"))
print(dh.add(2, 3))
'@
$appDir = Join-Path $dstDir 'app'
[IO.File]::WriteAllText((Join-Path $appDir 'use.impor'), ($use -replace "\r\n", "`n"), (New-Object Text.UTF8Encoding($false)))
Push-Location $appDir
$env:IMPOR_REGISTRY = $storeDir
$outDir = & python -m impor pkg install demo_hello 2>&1 | ForEach-Object { "$_" }
Say (($outDir -join "`n") -match '已安装 demo_hello') '从目录源安装成功'
$runDir = & python -m impor use.impor 2>&1 | ForEach-Object { "$_" }
Say (($runDir -join "`n") -match '你好，目录源') 'python -m impor 跑通（import 到装好的包）'
$vm = Join-Path $root 'imporc_core\build\imp.exe'
if (Test-Path $vm) {
    $runVm = & $vm use.impor 2>&1 | ForEach-Object { "$_" }
    Say (($runVm -join "`n") -match '你好，目录源') '原生 VM 跑通（两后端同结果）'
} else {
    "  [跳过] 没有 $vm（先跑 imporc_core\build.ps1 -NoTest）"
}
Pop-Location

# ---------- 链路二：HTTP 源 ----------
'== HTTP 源 =='
$port = 18231
$logf = Join-Path $tmp 'srv.log'
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = 'python'
$psi.Arguments = "`"$root\tools\registry_server.py`" --root `"$storeHttp`" --port $port --log `"$logf`""
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$srv = [System.Diagnostics.Process]::Start($psi)
try {
    Start-Sleep -Milliseconds 1500
    $base = "http://127.0.0.1:$port"
    $health = try { (Invoke-WebRequest "$base/healthz" -UseBasicParsing -TimeoutSec 5).Content } catch { '' }
    Say ($health -match 'ok') '服务探活 /healthz'

    # 清掉上一轮缓存，确保走网络
    Remove-Item -Recurse -Force (Join-Path $env:USERPROFILE '.impor\pkg\demo_hello') -ErrorAction SilentlyContinue

    Push-Location $pkg
    $outPub = & python -m impor pkg publish . --registry $base 2>&1 | ForEach-Object { "$_" }
    Pop-Location
    Say (($outPub -join "`n") -match '已发布 demo_hello') 'publish 走 HTTP（PUT 归档 + PUT index.json）'

    Push-Location $dstHttp
    & python -m impor pkg init app *> $null
    Pop-Location
    $app2 = Join-Path $dstHttp 'app'
    [IO.File]::WriteAllText((Join-Path $app2 'use.impor'), ($use -replace "\r\n", "`n"), (New-Object Text.UTF8Encoding($false)))
    Push-Location $app2
    $env:IMPOR_REGISTRY = $base
    $outHttp = & python -m impor pkg install demo_hello 2>&1 | ForEach-Object { "$_" }
    Say (($outHttp -join "`n") -match '已安装 demo_hello') '从 HTTP 源安装成功'
    $logTxt = if (Test-Path $logf) { Get-Content $logf -Encoding utf8 | Out-String } else { '' }
    Say ($logTxt -match 'GET /index\.json') '服务日志里有 GET /index.json'
    Say ($logTxt -match 'GET /demo_hello-0\.1\.0\.zip') '服务日志里有 GET 归档'
    $run2 = & python -m impor use.impor 2>&1 | ForEach-Object { "$_" }
    Say (($run2 -join "`n") -match '你好，目录源') 'HTTP 源装出来的包能跑'
    Pop-Location
} finally {
    if ($srv -and -not $srv.HasExited) { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue }
}

Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
if ($fail -gt 0) { "结果：$fail 项失败"; exit 1 }
'结果：目录源与 HTTP 源两条链路全部通过'
exit 0
