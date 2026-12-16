# 一次性回归：modbus_poll 的五个场景
# 用法：pwsh -File tools\regress_modbus.ps1
# 会自己起假从站、跑采集器、比对退出码与耗时，最后打一张汇总表。
$repo = Split-Path -Parent $PSScriptRoot
$exe = "$repo\apps\modbus_poll\modbus_poll.exe"
$slave = "$repo\tools\fake_modbus_slave.ps1"

function Run-Case([string]$name, [string[]]$pollArgs, $slaveArgs) {
    $proc = $null
    if ($slaveArgs) {
        # 路径里有空格（"Impor 5.17.0"），-ArgumentList 传数组时元素不会自动加引号，
        # 会被拆成两个参数，pwsh 直接 exit 64。必须自己加引号拼成一个字符串。
        $argLine = "-NoProfile -File `"$slave`" " + ($slaveArgs -join " ")
        $proc = Start-Process -FilePath "pwsh" -ArgumentList $argLine -PassThru -WindowStyle Hidden
        # pwsh 冷启动 + .NET 初始化约 1.5~2 秒，等短了会误判成"连不上"
        Start-Sleep -Seconds 3
        if ($proc.HasExited) { Write-Host "    !! 假从站已退出，exit=$($proc.ExitCode)" }
    }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $out = & $exe @pollArgs 2>&1
    $code = $LASTEXITCODE
    $sw.Stop()
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 200

    $ms = $sw.ElapsedMilliseconds
    Write-Host ""
    Write-Host ("### {0}" -f $name)
    Write-Host ("    exit = {0}   耗时 = {1} ms" -f $code, $ms)
    $tail = ($out | Select-Object -Last 3) -join " / "
    Write-Host ("    末行: {0}" -f $tail)
    return [pscustomobject]@{ Name = $name; Exit = $code; Ms = $ms }
}

$results = @()
$results += Run-Case "1 正常设备" @("127.0.0.1", "15020", "1", "0", "10", "3") @("-Port", "15020", "-Serve", "1")
$results += Run-Case "2 半死（连上不回）" @("127.0.0.1", "15041", "1", "0", "10", "3") @("-Port", "15041", "-Silent", "-SilentSeconds", "30", "-Serve", "5")
$results += Run-Case "3 连上即关" @("127.0.0.1", "15042", "1", "0", "10", "3") @("-Port", "15042", "-CloseAtOnce", "-Serve", "5")
$results += Run-Case "4 端口无人（本机拒绝）" @("127.0.0.1", "1", "1", "0", "10", "3") $null
$results += Run-Case "5 不可达地址（关键：原来卡 21 秒）" @("10.255.255.1", "502", "1", "0", "10", "3") $null

Write-Host ""
Write-Host "================ 汇总 ================"
$results | ForEach-Object { Write-Host ("  {0,-34} exit={1}  {2,6} ms" -f $_.Name, $_.Exit, $_.Ms) }
