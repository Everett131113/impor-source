# repro_build.ps1 —— 可复现构建门禁（HOST-POSITIONING.md 的 R4）
#
# 判据：同一份源码 + 同一个编译器 + 同一组开关 → 两次构建的 SHA-256 必须相同。
# 这条不是"尽量做到"，而是门禁：CI 里跑它，红了就是有人引入了不确定性
# （时间戳、随机盐、绝对路径、哈希顺序、临时文件名……都会让它红）。
#
# 用法：
#   pwsh -File tools/repro_build.ps1
#   pwsh -File tools/repro_build.ps1 -Source examples\quickstart\hello.impor -Sealed
#
# 退出码：0 可复现 / 1 不可复现（会打印两次哈希与首个差异偏移）

param(
    [string]$Source = "hello.impor",
    [string]$ImporExe = "impor_native.exe",
    [switch]$Sealed,
    [switch]$KeepArtifacts
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Push-Location $repo
try {
    if (-not (Test-Path -LiteralPath $Source)) {
        Write-Output "[FAIL] 找不到源码：$Source"
        exit 1
    }
    if (-not (Test-Path -LiteralPath $ImporExe)) {
        Write-Output "[FAIL] 找不到 CLI：$ImporExe"
        exit 1
    }

    $room = Join-Path $repo "_repro_room"
    if (Test-Path -LiteralPath $room) { Remove-Item -LiteralPath $room -Recurse -Force }
    New-Item -ItemType Directory -Path $room -Force | Out-Null

    $a = Join-Path $room "a.exe"
    $b = Join-Path $room "b.exe"
    $extra = @()
    if ($Sealed) { $extra += "--sealed" }

    foreach ($pair in @(@($a, '第一次'), @($b, '第二次'))) {
        $out = $pair[0]
        $label = $pair[1]
        $argv = @("build", $Source, "-o", $out, "--no-cache", "--quiet") + $extra
        $p = & (Join-Path $repo $ImporExe) @argv 2>&1
        if ($LASTEXITCODE -ne 0) {
            Write-Output "[FAIL] $label 构建失败，退出码 $LASTEXITCODE"
            $p | Select-Object -Last 8 | ForEach-Object { Write-Output "       $_" }
            exit 1
        }
        Start-Sleep -Milliseconds 1100   # 跨过一秒，防止"时间戳进产物"被同一秒掩盖
    }

    $ha = (Get-FileHash -LiteralPath $a -Algorithm SHA256).Hash
    $hb = (Get-FileHash -LiteralPath $b -Algorithm SHA256).Hash

    Write-Output ("第一次  {0}  {1:N0} 字节" -f $ha, (Get-Item -LiteralPath $a).Length)
    Write-Output ("第二次  {0}  {1:N0} 字节" -f $hb, (Get-Item -LiteralPath $b).Length)

    if ($ha -ne $hb) {
        $ba = [IO.File]::ReadAllBytes($a)
        $bb = [IO.File]::ReadAllBytes($b)
        $n = [Math]::Min($ba.Length, $bb.Length)
        $first = -1
        for ($i = 0; $i -lt $n; $i++) {
            if ($ba[$i] -ne $bb[$i]) { $first = $i; break }
        }
        if ($first -lt 0 -and $ba.Length -ne $bb.Length) { $first = $n }
        Write-Output "[FAIL] 不可复现：首个差异在偏移 $first"
        Write-Output "       这通常意味着一处非确定性（时间戳 / 随机数 / 绝对路径 / 哈希遍历顺序）被写进了产物"
        exit 1
    }

    Write-Output "[PASS] 可复现：两次构建 SHA-256 相同"
    if (-not $KeepArtifacts) {
        Remove-Item -LiteralPath $room -Recurse -Force
    }
    exit 0
}
finally {
    Pop-Location
}
