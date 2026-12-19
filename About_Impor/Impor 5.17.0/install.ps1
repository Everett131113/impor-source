<#
Impor (I++) 一行安装脚本  ——  Windows x64，不需要 Python

用法（在 PowerShell 里执行，任选一条）：
  $f="$env:TEMP\impor-install.ps1"; irm https://everett131113.github.io/Impor/install.ps1 -OutFile $f; & $f
  $f="$env:TEMP\impor-install.ps1"; irm https://cdn.jsdelivr.net/gh/Everett131113/Impor@main/install.ps1 -OutFile $f; & $f

可选参数：
  -Dir D:\Impor     安装目录（默认 D:\Impor；只允许装到 D 盘）
  -NoPath           不把安装目录加进用户 PATH
  -NoShortcut       不在桌面/开始菜单建快捷方式
  -Check            只做校验，不安装

它做的事：找最新 release → 下载 → 校验 SHA-256 → 解压到 D:\Impor → 建 impor.cmd → 进 PATH → 建快捷方式。
任何一步失败都会打印明确原因并退出（不会留下半截安装）。
#>
[CmdletBinding()]
param(
  [string]$Dir = 'D:\Impor',
  [string]$LocalZip = '',
  [switch]$NoPath,
  [switch]$NoShortcut,
  [switch]$Check
)

$ErrorActionPreference = 'Stop'
$Repo    = 'Everett131113/Impor'
$AssetRe = '^Impor-[\d.]+-Windows-x64\.zip$'

function Fail($msg) { Write-Host "安装失败：$msg" -ForegroundColor Red; exit 1 }
function Step($msg) { Write-Host "→ $msg" }

# 0. 环境检查
if (-not [Environment]::Is64BitOperatingSystem) { Fail '只支持 64 位 Windows' }
if ($PSVersionTable.PSVersion.Major -lt 5) { Fail "需要 PowerShell 5.1 或更高（当前 $($PSVersionTable.PSVersion)）" }
if ($Dir -notmatch '^[Dd]:\\') { Fail "只允许装到 D 盘，例如 -Dir D:\Impor（收到 $Dir）" }

# 1. 找最新 release
Step "查询最新版本（$Repo）"
$headers = @{ 'User-Agent' = 'impor-install' }
try {
  $rel = Invoke-RestMethod "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers -TimeoutSec 30
} catch {
  Fail "取不到 release 信息（网络被拦或 GitHub 不可达）：$($_.Exception.Message)"
}
$asset = $rel.assets | Where-Object { $_.name -match $AssetRe } | Select-Object -First 1
if (-not $asset) { Fail "release $($rel.tag_name) 里没有匹配 $AssetRe 的包" }
$ver = $rel.tag_name.TrimStart('v')
Step "版本 $ver，包 $($asset.name)（$([math]::Round($asset.size/1MB,2)) MB）"

# 2. 下载 + 校验
$tmp = Join-Path $env:TEMP ("impor-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$zip = Join-Path $tmp $asset.name

$want = $null
$shaAsset = $rel.assets | Where-Object { $_.name -eq "$($asset.name).sha256" } | Select-Object -First 1
$shaUrls = @()
if ($shaAsset) { $shaUrls += $shaAsset.browser_download_url }
$shaUrls += "https://everett131113.github.io/Impor/downloads/$($asset.name).sha256"
foreach ($su in $shaUrls) {
  if ($want) { break }
  try {
    $shaTxt = (Invoke-WebRequest -Uri $su -UseBasicParsing -TimeoutSec 30).Content
    if ($shaTxt -is [byte[]]) { $shaTxt = [Text.Encoding]::ASCII.GetString($shaTxt) }
    $want = (($shaTxt -split '\s+') | Where-Object { $_ -match '^[0-9a-fA-F]{64}$' } | Select-Object -First 1)
    if ($want) { $want = $want.ToUpper() }
  } catch { }
}

function Get-File($url, $out) {
  $curl = (Get-Command curl.exe -ErrorAction SilentlyContinue).Source
  if ($curl) {
    & $curl -L --fail --progress-bar --retry 3 --retry-delay 2 --connect-timeout 20 --max-time 1800 -o $out $url
    return ($LASTEXITCODE -eq 0)
  }
  try { Invoke-WebRequest -Uri $url -OutFile $out -UseBasicParsing -TimeoutSec 1800; return $true } catch { return $false }
}

if ($LocalZip) {
  if (-not (Test-Path -LiteralPath $LocalZip)) { Fail "找不到 -LocalZip 指定的文件：$LocalZip" }
  Step "使用本地包 $LocalZip"
  Copy-Item -LiteralPath $LocalZip -Destination $zip -Force
} else {
  $mirrors = @(
    "https://everett131113.github.io/Impor/downloads/$($asset.name)",
    $asset.browser_download_url,
    "https://ghfast.top/$($asset.browser_download_url)",
    "https://gh-proxy.com/$($asset.browser_download_url)"
  )
  $ok = $false
  foreach ($m in $mirrors) {
    $host_ = if ($m -match '^https?://([^/]+)') { $Matches[1] } else { $m }
    Step "下载（$host_）"
    if (Get-File $m $zip) {
      if ($want) {
        $h = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
        if ($h -ne $want) { Step "校验不符，换下一个源"; continue }
      }
      $ok = $true; break
    } else { Step '这个源失败，换下一个' }
  }
  if (-not $ok) { Fail '所有下载源都失败。可以手动下载 zip 后加 -LocalZip <路径> 安装' }
}

$got = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
if ($want) {
  if ($got -ne $want) { Fail "SHA-256 不一致：期望 $want，实际 $got" }
  Step "SHA-256 校验通过（$($got.Substring(0,16))…）"
} else {
  Step "没有 .sha256 资产，跳过校验（实际 $($got.Substring(0,16))…）"
}
if ($Check) { Step '只校验模式，结束'; Remove-Item -LiteralPath $tmp -Recurse -Force; exit 0 }

# 3. 解压
Step "解压到 $Dir"
if (Test-Path -LiteralPath $Dir) {
  $bak = "$Dir\_旧版本_" + (Get-Date -Format 'yyyyMMdd-HHmmss')
  try { Rename-Item -LiteralPath $Dir -NewName (Split-Path $bak -Leaf); Step "旧目录已改名为 $bak" }
  catch { Fail "目录 $Dir 已存在且无法改名（有文件被占用？）：$($_.Exception.Message)" }
}
New-Item -ItemType Directory -Force -Path $Dir | Out-Null
Expand-Archive -LiteralPath $zip -DestinationPath $Dir -Force
$exe = Get-ChildItem -LiteralPath $Dir -Recurse -Filter 'impor_native.exe' | Select-Object -First 1
if (-not $exe) { Fail '解压后找不到 impor_native.exe，包可能损坏' }

# 4. 生成 impor.cmd
$cmd = Join-Path $Dir 'impor.cmd'
$relExe = $exe.FullName.Substring($Dir.TrimEnd('\').Length + 1)
@"
@echo off
setlocal
set "IMPOR_HOME=%~dp0"
"%~dp0$relExe" %*
"@ | Set-Content -LiteralPath $cmd -Encoding ASCII
Step "已生成 $cmd"

# 5. 进 PATH
if (-not $NoPath) {
  $old = [Environment]::GetEnvironmentVariable('Path', 'User')
  if (($old -split ';') -notcontains $Dir) {
    [Environment]::SetEnvironmentVariable('Path', ($old.TrimEnd(';') + ';' + $Dir), 'User')
    $env:Path = $env:Path.TrimEnd(';') + ';' + $Dir
    Step "已加入用户 PATH（新开终端生效）"
  } else {
    Step 'PATH 里已存在，跳过'
  }
}

# 6. 快捷方式
if (-not $NoShortcut) {
  $sh = New-Object -ComObject WScript.Shell
  $targets = @((Join-Path ([Environment]::GetFolderPath('Desktop')) 'Impor 命令行.lnk'))
  $sm = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Impor 命令行.lnk'
  $targets += $sm
  foreach ($t in $targets) {
    $s = $sh.CreateShortcut($t)
    $s.TargetPath = "$env:COMSPEC"
    $s.Arguments = "/k `"$cmd`""
    $s.WorkingDirectory = $Dir
    $s.Description = "Impor (I++) $ver · 原生命令行（不需要 Python）"
    if (Test-Path (Join-Path $Dir 'assets\impor.ico')) { $s.IconLocation = (Join-Path $Dir 'assets\impor.ico') + ',0' }
    $s.Save()
  }
  Step '已在桌面和开始菜单建「Impor 命令行」快捷方式'
}

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue

# 7. 冒烟测试：真的跑一段打包进来的程序
Step '冒烟测试（跑 examples\quickstart\hello.impor）'
$hello = Join-Path $Dir 'examples\quickstart\hello.impor'
$sw = [Diagnostics.Stopwatch]::StartNew()
Push-Location $Dir
try {
  $out = & $exe.FullName run 'examples\quickstart\hello.impor' 2>&1 | Out-String
} catch { $out = "冒烟测试失败：$($_.Exception.Message)" }
Pop-Location
$sw.Stop()
$ok = $out -match 'Impor'
Step ("冒烟结果：" + (($out -split "`r?`n" | Where-Object { $_ -and $_ -notmatch '已生成' }) | Select-Object -First 3) -join ' / ')
Step ("耗时 {0:N2} s" -f $sw.Elapsed.TotalSeconds)

Write-Host ''
Write-Host "装好了：Impor $ver → $Dir" -ForegroundColor Green
Write-Host '下一步（新开一个终端）：'
Write-Host '  impor repl                 交互式敲代码'
Write-Host '  impor new hello.impor      新建脚本'
Write-Host '  impor run hello.impor      运行'
Write-Host '  impor help                 全部子命令'
if (-not $ok) { Write-Host '注意：冒烟测试没看到预期输出，请把上面几行发给开发者' -ForegroundColor Yellow }

