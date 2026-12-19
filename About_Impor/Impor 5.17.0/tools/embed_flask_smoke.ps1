# embed_flask_smoke.ps1 —— Python 宿主嵌入回归（Flask + imp_embed + 错误契约）
# 断言的是真实 HTTP 状态码与真实 JSON 字段，不是「脚本没报错」。
param([int]$Port = 18301)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$demo = Join-Path $root 'hosts\python\flask_demo'
$pass = 0; $fail = 0
function Ok($name, $cond, $detail) {
    if ($cond) { $script:pass++; "  [ok]   $name  $detail" }
    else { $script:fail++; "  [FAIL] $name  $detail" }
}

$env:PORT = "$Port"
$p = Start-Process -FilePath python -ArgumentList 'app.py' -PassThru -WorkingDirectory $demo `
    -RedirectStandardOutput (Join-Path $env:TEMP 'flask_smoke.out') `
    -RedirectStandardError (Join-Path $env:TEMP 'flask_smoke.err')
$base = "http://127.0.0.1:$Port"
try {
    $ready = $false
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        try { $null = Invoke-WebRequest "$base/" -TimeoutSec 2 -SkipHttpErrorCheck; $ready = $true; break } catch { }
    }
    Ok '服务起来' $ready "$base"

    $r = Invoke-WebRequest "$base/" -SkipHttpErrorCheck -TimeoutSec 10
    Ok 'GET / 返回演示页' ($r.StatusCode -eq 200 -and $r.Content -match '工单分级') ("{0} {1}B" -f $r.StatusCode, $r.RawContentLength)

    $r = Invoke-WebRequest "$base/api/execute" -Method Post -ContentType 'application/json' `
        -Body '{"fn":"grade","args":["1999"]}' -SkipHttpErrorCheck -TimeoutSec 10
    $j = $r.Content | ConvertFrom-Json
    Ok '正常规则 1999 → P1' ($r.StatusCode -eq 200 -and $j.result -eq 'P1') ("{0} result={1}" -f $r.StatusCode, $j.result)

    $r = Invoke-WebRequest "$base/api/execute" -Method Post -ContentType 'application/json' `
        -Body '{"fn":"grade","args":["55"]}' -SkipHttpErrorCheck -TimeoutSec 10
    $j = $r.Content | ConvertFrom-Json
    Ok '正常规则 55 → P3' ($r.StatusCode -eq 200 -and $j.result -eq 'P3') ("{0} result={1}" -f $r.StatusCode, $j.result)

    $r = Invoke-WebRequest "$base/api/execute" -Method Post -ContentType 'application/json' `
        -Body '{"fn":"boom","args":[]}' -SkipHttpErrorCheck -TimeoutSec 10
    $j = $r.Content | ConvertFrom-Json
    Ok '故障规则返回 400' ($r.StatusCode -eq 400 -and $j.ok -eq $false) ("{0}" -f $r.StatusCode)
    Ok '错误码是 E1001' ($j.code -eq 'E1001') $j.code
    Ok '四段式字段齐全' ([bool]$j.message -and [bool]$j.why -and [bool]$j.fix -and [bool]$j.docs) ('why=' + $j.why.Length + ' fix=' + $j.fix.Length)
    Ok '带行号' ($j.line -gt 0) ('line=' + $j.line)
    Ok '进程存活（错误没带崩宿主）' (-not $p.HasExited) 'alive'
}
finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
}

""
"embed flask smoke: $pass 通过 / $fail 失败"
if ($fail -gt 0) { exit 1 } else { exit 0 }
