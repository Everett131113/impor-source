param(
    [switch]$AddPath
)

$ErrorActionPreference = 'Stop'
$home2 = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $home2 'impor_native.exe'
$imporc = Join-Path $home2 'impor\imporc.exe'

if (-not (Test-Path $exe)) {
    if (-not (Test-Path $imporc)) {
        Write-Host "[install] 失败：既没有 impor_native.exe，也没有 impor\imporc.exe"
        exit 1
    }
    Write-Host '[install] 正在用 imporc 生成 impor_native.exe（首次，约 30 秒）...'
    & $imporc build (Join-Path $home2 'launcher\impor_cli.impor') -o $exe
    if (-not (Test-Path $exe)) {
        Write-Host '[install] 失败：imporc 没能生成 impor_native.exe'
        exit 1
    }
}

$bin = Join-Path $env:LOCALAPPDATA 'Impor\bin'
New-Item -ItemType Directory -Force -Path $bin | Out-Null
$shim = Join-Path $bin 'impor.cmd'
$body = "@echo off`r`n`"$exe`" %*`r`n"
Set-Content -LiteralPath $shim -Value $body -Encoding Ascii

Write-Host "[install] 已生成命令包装：$shim"

if ($AddPath) {
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    if ($null -eq $userPath) { $userPath = '' }
    if ($userPath -notlike "*$bin*") {
        $newPath = if ($userPath.TrimEnd(';') -eq '') { $bin } else { $userPath.TrimEnd(';') + ';' + $bin }
        [Environment]::SetEnvironmentVariable('Path', $newPath, 'User')
        Write-Host "[install] 已把 $bin 写入用户 PATH（新开终端生效）"
    } else {
        Write-Host "[install] 用户 PATH 里已经有 $bin"
    }
} else {
    Write-Host '[install] 没有改动 PATH。要加到 PATH 再跑一次：'
    Write-Host "          powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`" -AddPath"
    Write-Host "          或者自己把这个目录加进去：$bin"
}

Write-Host ''
& $exe version
Write-Host ''
Write-Host '[install] 完成。整条链是 impor.exe -> imporc.exe -> 随包 tcc，不需要 Python。'