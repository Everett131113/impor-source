# pkg_smoke.ps1 —— 包管理器最小可用（init/add/run + 静态索引）端到端回归
# 只认实跑数字：每一步都断言真实产物、真实字节、真实输出。
# 用法: pwsh -File tools\pkg_smoke.ps1 [-Keep]
param([switch]$Keep)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:PYTHONPATH = $root
$T = Join-Path $root '_lab\pkg_smoke'
if (Test-Path $T) { Remove-Item $T -Recurse -Force -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Path $T -Force | Out-Null
$env:IMPOR_REGISTRY = Join-Path $T 'store'
$cache = Join-Path $env:USERPROFILE '.impor\pkg'

$pass = 0; $fail = 0
function Ok($name, $cond, $detail) {
    if ($cond) { $script:pass++; "  [ok]   $name  $detail" }
    else { $script:fail++; "  [FAIL] $name  $detail" }
}
function Run($args_, $cwd) {
    Push-Location $cwd
    try { $out = & python -m impor @args_ 2>&1; $code = $LASTEXITCODE }
    finally { Pop-Location }
    return @{ out = ($out | Out-String); code = $code }
}

"== 1. 出版商：init + publish 到本地静态索引 =="
$r = Run @('pkg', 'init', 'demo_pkg') $T
Ok 'init 建包项目' (Test-Path "$T\demo_pkg\impor.toml") $T\demo_pkg
Remove-Item "$T\demo_pkg\main.impor", "$T\demo_pkg\lib" -Recurse -Force -ErrorAction SilentlyContinue
Set-Content -Path "$T\demo_pkg\demo_pkg.impor" -Encoding utf8 -Value @'
def hello()
    return "hi from demo_pkg"

def add2(a: int, b: int) -> int
    return a + b
'@
$r = Run @('pkg', 'publish', '--registry', $env:IMPOR_REGISTRY) "$T\demo_pkg"
$zip = "$T\store\demo_pkg-0.1.0.zip"
Ok 'publish 生成归档' (Test-Path $zip) ((Get-Item $zip -ErrorAction SilentlyContinue).Length.ToString() + 'B')
$idx = Get-Content "$T\store\index.json" -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json
$shaIdx = $idx.packages.demo_pkg.'0.1.0'.sha256
$shaZip = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
Ok 'static index.json 哈希与归档一致' ($shaIdx -eq $shaZip) $shaIdx.Substring(0,12)

"== 2. 消费方：init + add（从静态索引）=="
$r = Run @('pkg', 'init', 'myapp') $T
$r = Run @('pkg', 'add', 'demo_pkg') "$T\myapp"
Ok 'add 装进 vendor' (Test-Path "$T\myapp\lib\demo_pkg") 'lib\demo_pkg'
$toml = Get-Content "$T\myapp\impor.toml" -Raw
Ok 'impor.toml 声明依赖' ($toml -match 'demo_pkg\s*=\s*".*0\.1\.0') 'demo_pkg'
$lockTxt = Get-Content "$T\myapp\impor.lock" -Raw -ErrorAction SilentlyContinue
Ok 'impor.lock 记了 sha256' ($lockTxt -match $shaIdx.Substring(0,16)) 'sha256 前缀匹配'

"== 3. run：两后端输出必须一致 =="
Set-Content -Path "$T\myapp\main.impor" -Encoding utf8 -Value @'
import demo_pkg

print(demo_pkg.hello())
print(demo_pkg.add2(3, 4))
'@
$r = Run @('pkg', 'run') "$T\myapp"
$pyOut = ($r.out -split "\r?\n" | Where-Object { $_ -notmatch '^\$ impor' }) -join "`n"
Ok 'pkg run（Python 后端）' ($r.out -match 'hi from demo_pkg' -and $r.out -match '(?m)^7\s*$') 'hi / 7'
$exe = "$T\myapp\native.exe"
& "$root\impor\imporc.exe" build "$T\myapp\main.impor" -o $exe 2>&1 | Out-Null
$natOut = if (Test-Path $exe) { (& $exe 2>&1 | Out-String) } else { '' }
Ok '原生 exe 构建并运行' (Test-Path $exe) ((Get-Item $exe -ErrorAction SilentlyContinue).Length.ToString() + 'B')
Ok '两后端输出一致' (($natOut.Trim() -eq 'hi from demo_pkg' + "`n" + '7') -or ($natOut -match 'hi from demo_pkg' -and $natOut -match '(?m)^7\s*$')) 'hi / 7'

"== 4. 可复现打包：同内容两次同哈希 =="
$r = Run @('pkg', 'pack', '--out', "$T\a1.zip") "$T\demo_pkg"
$r = Run @('pkg', 'pack', '--out', "$T\a2.zip") "$T\demo_pkg"
$h1 = (Get-FileHash "$T\a1.zip").Hash; $h2 = (Get-FileHash "$T\a2.zip").Hash
Ok '确定性 zip' ($h1 -eq $h2) $h1.Substring(0,12)

"== 5. 新机器还原：删 lib + 删缓存后 --frozen 必须自包含 =="
Remove-Item "$T\myapp\lib" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $cache 'demo_pkg') -Recurse -Force -ErrorAction SilentlyContinue
$r = Run @('pkg', 'install', '--frozen') "$T\myapp"
Ok '--frozen 复原缓存' (Test-Path (Join-Path $cache 'demo_pkg')) 'cache'
Ok '--frozen 复原 vendor' (Test-Path "$T\myapp\lib\demo_pkg") 'lib\demo_pkg'
$r = Run @('pkg', 'run') "$T\myapp"
Ok '复原后仍能 run' ($r.out -match 'hi from demo_pkg') 'hi'

"== 6. 错误路径必须干净 =="
$r = Run @('pkg', 'add', 'no_such_pkg_xyz') "$T\myapp"
Ok '缺包报错且非零退出' ($r.code -ne 0 -and $r.out -match '找不到包') ('exit=' + $r.code)

"== 7. 锁校验 =="
$r = Run @('pkg', 'check') "$T\myapp"
Ok 'pkg check 通过' ($r.code -eq 0 -and $r.out -match '校验通过') ($r.out.Trim() -replace "\s+", ' ')

"== 8. HTTP 静态源（真实 GET）：任何静态服务器都能当源 =="
$httpPort = 18402
$srv = Start-Process -FilePath python -ArgumentList '-m', 'http.server', "$httpPort" `
    -WorkingDirectory "$T\store" -PassThru `
    -RedirectStandardOutput (Join-Path $env:TEMP 'pkg_smoke_http.out') `
    -RedirectStandardError (Join-Path $env:TEMP 'pkg_smoke_http.err')
try {
    $up = $false
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        try { $null = Invoke-WebRequest "http://127.0.0.1:$httpPort/index.json" -TimeoutSec 2; $up = $true; break } catch { }
    }
    Ok '静态服务就绪' $up ("127.0.0.1:$httpPort")
    $env:IMPOR_REGISTRY = "http://127.0.0.1:$httpPort"
    $r = Run @('pkg', 'init', 'httpapp') $T
    Set-Content -Path "$T\httpapp\main.impor" -Encoding utf8 -Value @'
import demo_pkg

print(demo_pkg.add2(40, 2))
'@
    Remove-Item (Join-Path $cache 'demo_pkg') -Recurse -Force -ErrorAction SilentlyContinue
    $r = Run @('pkg', 'add', 'demo_pkg') "$T\httpapp"
    Ok 'HTTP 源装包成功' (Test-Path "$T\httpapp\lib\demo_pkg") 'lib\demo_pkg'
    $r = Run @('pkg', 'run') "$T\httpapp"
    Ok 'HTTP 装的包能跑' ($r.out -match '(?m)^42\s*$') '42'
    $log = Get-Content (Join-Path $env:TEMP 'pkg_smoke_http.err') -Raw -ErrorAction SilentlyContinue
    Ok '服务端日志有 GET 归档' ($log -match 'GET /demo_pkg-0\.1\.0\.zip') 'GET zip'
}
finally {
    if ($srv -and -not $srv.HasExited) { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue }
}

""
"pkg smoke: $pass 通过 / $fail 失败"
if (-not $Keep -and (Test-Path $T)) { Remove-Item $T -Recurse -Force -ErrorAction SilentlyContinue }
if ($fail -gt 0) { exit 1 } else { exit 0 }
