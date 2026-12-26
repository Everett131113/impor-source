<#
Impor (I++) 一行安装脚本  ——  Windows x64，不需要 Python

用法（在 PowerShell 里执行，任选一条）：
  $f="$env:TEMP\impor-install.ps1"; irm https://everett131113.github.io/Impor/install.ps1 -OutFile $f; & $f
  $f="$env:TEMP\impor-install.ps1"; irm https://cdn.jsdelivr.net/gh/Everett131113/Impor@main/install.ps1 -OutFile $f; & $f

可选参数：
  -Dir D:\Impor     安装目录（默认 D:\Impor；安装时只允许装到 D 盘）
  -NoPath           不把安装目录加进用户 PATH
  -NoShortcut       不在桌面/开始菜单建快捷方式
  -NoFileType       不注册 .impor 文件关联与图标
  -Check            只做校验，不安装
  -Uninstall        卸载（按 -Dir 找到安装目录，删干净 PATH / 快捷方式 / .impor 关联 / 目录）

它做的事：找最新 release → 下载 → 校验 SHA-256 → 解压到 D:\Impor → 建 impor.cmd → 进 PATH → 建快捷方式 → 注册 .impor 关联。
任何一步失败都会打印明确原因并退出（不会留下半截安装）。

5.18（G5/G6）：补上卸载闭环与文件关联。之前只有装没有卸，装完双击 .impor 也没有图标。
#>
[CmdletBinding()]
param(
  [string]$Dir = 'D:\Impor',
  [string]$LocalZip = '',
  [switch]$NoPath,
  [switch]$NoShortcut,
  [switch]$NoFileType,
  [switch]$Check,
  [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$Repo    = 'Everett131113/Impor'
# 5.18：允许 -alpha / -beta 这类后缀，否则自己打的 5.18.0-alpha 包 install.ps1 认不出来。
$AssetRe = '^Impor-[\d.]+(-[A-Za-z0-9.]+)?-Windows-x64\.zip$'

function Fail($msg) { Write-Host "安装失败：$msg" -ForegroundColor Red; exit 1 }
function Step($msg) { Write-Host "→ $msg" }

# ---------------- 安装目录必须是纯 ASCII（5.18.0-beta 实测结论） ----------------
# 自举编译器 imporc 用 system() 拉起 tcc，命令行字符串是 UTF-8，而 cmd.exe 按 ANSI
# 代码页解码。路径里只要有中文，tcc 的路径就解不出来，`impor run/build` 一律报
#   The system cannot find the path specified. / C 编译失败，未生成产物 rc=1
# 实测：D:\Impor_发布验证（中文）失败，D:\ImporTest_ascii 与 %TEMP%\ImporTest_ascii 都成功。
# 装到中文目录不是能修好的小问题，是编译器调用链的口径问题——所以在装之前就拦住，
# 而不是让人装完再撞一脸怪错。
if (-not $Uninstall -and $Dir -match '[^\x20-\x7E]') {
    Fail @"
安装目录含中文或其它非 ASCII 字符：$Dir
  Impor 的自举编译链（imporc → tcc）在非 ASCII 路径下会报
  「The system cannot find the path specified / C 编译失败」。
  请换一个纯英文目录，例如： -Dir D:\Impor
"@
}

# ---------------- 卸载（5.18 / G5） ----------------
if ($Uninstall) {
  Write-Host "卸载 Impor：$Dir"
  if (-not (Test-Path -LiteralPath $Dir)) { Fail "目录不存在：$Dir" }
  $looksImpor = (Test-Path -LiteralPath (Join-Path $Dir 'impor_native.exe')) -or
                (Test-Path -LiteralPath (Join-Path $Dir 'impor.cmd')) -or
                (Test-Path -LiteralPath (Join-Path $Dir 'impor\imporc.exe'))
  if (-not $looksImpor) { Fail "$Dir 不像 Impor 安装目录（没有 impor_native.exe / impor.cmd），已中止，什么都没删" }

  # 1. PATH
  $old = [Environment]::GetEnvironmentVariable('Path', 'User')
  $parts = @($old -split ';' | Where-Object { $_ -and $_.TrimEnd('\') -ne $Dir.TrimEnd('\') })
  if ($parts.Count -ne @($old -split ';' | Where-Object { $_ }).Count) {
    [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
    Step '已从用户 PATH 移除'
  } else { Step 'PATH 里没有这一项，跳过' }

  # 2. 快捷方式
  $lnks = @(
    (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Impor 命令行.lnk'),
    (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Impor 命令行.lnk')
  )
  foreach ($l in $lnks) { if (Test-Path -LiteralPath $l) { Remove-Item -LiteralPath $l -Force; Step "已删除快捷方式 $l" } }

  # 3. .impor 关联
  $reg = Join-Path $Dir 'tools\register-impor-filetype.ps1'
  if (Test-Path -LiteralPath $reg) {
    & $reg -Uninstall | Out-Null
    Step '已撤销 .impor 文件关联（调用随包脚本）'
  } else {
    foreach ($k in '.impor', 'Impor.Source') {
      $p = "HKCU:\Software\Classes\$k"
      if (Test-Path $p) { Remove-Item $p -Recurse -Force; Step "已删除注册表项 $k" }
    }
  }
  $fe = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.impor'
  if (Test-Path $fe) { Remove-Item $fe -Recurse -Force; Step '已清掉资源管理器的 .impor 打开方式记忆' }

  # 4. 目录
  try {
    Remove-Item -LiteralPath $Dir -Recurse -Force
    Step "已删除安装目录 $Dir"
  } catch { Fail "目录删不掉（有文件被占用？先关掉正在运行的 impor / 编辑器）：$($_.Exception.Message)" }

  Write-Host ''
  Write-Host "卸载完成。旧版本备份目录（$Dir\_旧版本_*）如果存在，已随目录一起删除。" -ForegroundColor Green
  exit 0
}

# 0. 环境检查
if (-not [Environment]::Is64BitOperatingSystem) { Fail '只支持 64 位 Windows' }
if ($PSVersionTable.PSVersion.Major -lt 5) { Fail "需要 PowerShell 5.1 或更高（当前 $($PSVersionTable.PSVersion)）" }
if ($Dir -notmatch '^[Dd]:\\') { Fail "只允许装到 D 盘，例如 -Dir D:\Impor（收到 $Dir）" }

# 1. 找最新 release
Step "查询最新版本（$Repo）"
$headers = @{ 'User-Agent' = 'impor-install' }
# 5.18：-LocalZip 时整段跳过 release 查询——离线也能装，且不会出现
# "查询到 5.17.5、实际装的是 5.18.0-alpha" 这种自相矛盾的提示。
$rel = $null
$asset = $null
$ver = ''
if (-not $LocalZip) {
  Step "查询最新版本（$Repo）"
  try {
    $rel = Invoke-RestMethod "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers -TimeoutSec 30
  } catch {
    Fail "取不到 release 信息（网络被拦或 GitHub 不可达）：$($_.Exception.Message)"
  }
  $asset = $rel.assets | Where-Object { $_.name -match $AssetRe } | Select-Object -First 1
  if (-not $asset) { Fail "release $($rel.tag_name) 里没有匹配 $AssetRe 的包" }
  $ver = $rel.tag_name.TrimStart('v')
  Step "版本 $ver，包 $($asset.name)（$([math]::Round($asset.size/1MB,2)) MB）"
} else {
  Step '离线安装（-LocalZip），跳过 release 查询'
}

# 2. 下载 + 校验
$tmp = Join-Path $env:TEMP ("impor-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$zip = Join-Path $tmp $(if ($asset) { $asset.name } else { Split-Path -Leaf $LocalZip })

$want = $null
if ($asset) {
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
  # 5.18：本地包优先用摆在它旁边的 .sha256（make_dist.ps1 会生成）。
  # 之前这里仍去拿远端 release 的哈希，拿本地包一装就是"SHA-256 不一致"。
  $want = $null
  $shaLocal = "$LocalZip.sha256"
  if (Test-Path -LiteralPath $shaLocal) {
    $want = ((Get-Content -LiteralPath $shaLocal -Raw) -split '\s+' |
             Where-Object { $_ -match '^[0-9a-fA-F]{64}$' } | Select-Object -First 1)
    if ($want) { $want = $want.ToUpper(); Step "用本地 .sha256 校验" }
  }
  if (-not $want) { Step '本地包没有 .sha256，跳过校验（实际哈希在下面打印）' }
  if ((Split-Path -Leaf $LocalZip) -match 'Impor-(.+)-Windows-x64\.zip$') {
    $ver = $Matches[1]
    Step "本地包版本 $ver"
  }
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
if (-not $ver -and (Test-Path -LiteralPath (Join-Path $Dir 'VERSION'))) {
  $ver = (Get-Content -LiteralPath (Join-Path $Dir 'VERSION') -Raw).Trim()
}

# 4. impor.cmd —— 包自带的那份才是对的，必须保留
#
# 5.18.0-beta 修：这里原来无条件重写成四行 stub（只调 impor_native.exe），
# 把包内那份的 IMPOR_CC 探测、pkg 别名、双击 .impor 直接 run 全丢了。
# 后果是「装是装上了，但 impor build 一律报 C 编译失败」——实测 D:\Impor_发布验证
# 装完冒烟就翻在这：hello.impor 第 2 行 C 编译失败 rc=1。
$cmd = Join-Path $Dir 'impor.cmd'
$relExe = $exe.FullName.Substring($Dir.TrimEnd('\').Length + 1)
if ((Test-Path -LiteralPath $cmd) -and ((Get-Content -LiteralPath $cmd -Raw) -match 'impor_native\.exe')) {
  Step "沿用包内 impor.cmd（保留 IMPOR_CC 探测与 pkg 别名）"
} else {
  # 包里没带时才自己生成——内容与 make_dist 产出的那份一致，不再退化成 stub。
  @"
@echo off
setlocal
set "HERE=%~dp0"
rem locate a C compiler for 'impor build': IMPOR_CC wins, then common spots
if not defined IMPOR_CC (
  for %%D in (
    "%HERE%impor\tcc\win32\x86_64-win32-tcc.exe"
    "%HERE%impor\tcc\win32\tcc.exe"
    "%HERE%toolchains\w64devkit\bin\gcc.exe"
    "%HERE%..\toolchains\w64devkit\bin\gcc.exe"
  ) do if not defined IMPOR_CC if exist %%D set "IMPOR_CC=%%~D"
)
rem pkg aliases: native CLI only knows "pkg <sub>", map the common spellings
if /i "%~1"=="installed" ( "%HERE%$relExe" pkg list & exit /b %errorlevel% )
if /i "%~1"=="install"   ( "%HERE%$relExe" pkg install %2 & exit /b %errorlevel% )
if /i "%~1"=="remove"    ( "%HERE%$relExe" pkg remove %2 & exit /b %errorlevel% )
if /i "%~1"=="uninstall" ( "%HERE%$relExe" pkg remove %2 & exit /b %errorlevel% )
if /i "%~x1"==".impor" (
  "%HERE%$relExe" run %*
) else (
  "%HERE%$relExe" %*
)
set "RC=%errorlevel%"
if not "%RC%"=="0" if not defined IMPOR_CC (
  echo [hint] no C compiler found - looked in impor\tcc\win32 and toolchains\w64devkit
  echo        this package ships tcc at impor\tcc\win32\x86_64-win32-tcc.exe
)
exit /b %RC%
"@ | Set-Content -LiteralPath $cmd -Encoding ASCII
  Step "包里没有 impor.cmd，已按完整版生成 $cmd"
}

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
    foreach ($ic in @((Join-Path $Dir 'assets\impor.ico'), (Join-Path $Dir 'impor-lang.ico'))) {
      if (Test-Path -LiteralPath $ic) { $s.IconLocation = $ic + ',0'; break }
    }
    $s.Save()
  }
  Step '已在桌面和开始菜单建「Impor 命令行」快捷方式'
}

# 6.5 .impor 文件关联与图标（5.18 / G6）
# 只写 HKCU\Software\Classes，不碰 HKLM，不需要管理员；-Uninstall 会原样删掉。
if (-not $NoFileType) {
  $ico = Join-Path $Dir 'impor-lang.ico'
  if (-not (Test-Path -LiteralPath $ico)) { $ico = Join-Path $Dir 'assets\impor.ico' }
  $cli = Join-Path $Dir 'impor_native.exe'
  if ((Test-Path -LiteralPath $cli) -and (Test-Path -LiteralPath $ico)) {
    $ext = 'HKCU:\Software\Classes\.impor'
    New-Item -Path $ext -Force | Out-Null
    Set-Item -Path $ext -Value 'Impor.Source'
    New-ItemProperty -Path $ext -Name 'Content Type' -Value 'text/plain' -PropertyType String -Force | Out-Null
    New-ItemProperty -Path $ext -Name 'PerceivedType' -Value 'text' -PropertyType String -Force | Out-Null
    New-Item -Path "$ext\OpenWithProgids" -Force | Out-Null
    New-ItemProperty -Path "$ext\OpenWithProgids" -Name 'Impor.Source' -Value '' -PropertyType String -Force | Out-Null

    $prog = 'HKCU:\Software\Classes\Impor.Source'
    New-Item -Path $prog -Force | Out-Null
    Set-Item -Path $prog -Value 'Impor 源文件'
    New-Item -Path "$prog\DefaultIcon" -Force | Out-Null
    Set-Item -Path "$prog\DefaultIcon" -Value ("`"$ico`",0")
    foreach ($v in @(@{n='open';  a='editor'; d='用 Impor 编辑器打开'},
                     @{n='run';   a='run';    d='运行这个 .impor'})) {
      New-Item -Path "$prog\shell\$($v.n)\command" -Force | Out-Null
      Set-Item -Path "$prog\shell\$($v.n)" -Value $v.d
      Set-Item -Path "$prog\shell\$($v.n)\command" -Value ("`"$cli`" $($v.a) `"%1`"")
    }
    & ie4uinit.exe -show 2>$null
    Step '已注册 .impor 文件关联与图标（双击用 Impor 编辑器打开）'
  } else {
    Step '包里没有 impor_native.exe 或图标，跳过 .impor 关联'
  }
}

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue

# 7. 冒烟测试：真的跑一段打包进来的程序
# 5.18：包根就有 hello.impor（make_dist.ps1 生成），不再去指 examples\quickstart\
# ——那个目录不在发行包里，冒烟必然"找不到脚本"，等于每次安装都报一次假故障。
$smoke = 'hello.impor'
if (-not (Test-Path -LiteralPath (Join-Path $Dir $smoke))) {
  $cand = Get-ChildItem -LiteralPath $Dir -Recurse -Filter 'hello.impor' -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($cand) { $smoke = $cand.FullName.Substring($Dir.TrimEnd('\').Length + 1) } else { $smoke = '' }
}
if ($smoke) {
  Step "冒烟测试（跑 $smoke）"
  $sw = [Diagnostics.Stopwatch]::StartNew()
  Push-Location $Dir
  try { $out = & $exe.FullName run $smoke 2>&1 | Out-String } catch { $out = "冒烟测试失败：$($_.Exception.Message)" }
  Pop-Location
  $sw.Stop()
  $ok = $out -match 'Impor'
  Step ("冒烟结果：" + (($out -split "`r?`n" | Where-Object { $_ -and $_ -notmatch '已生成' }) | Select-Object -First 3) -join ' / ')
  Step ("耗时 {0:N2} s" -f $sw.Elapsed.TotalSeconds)
} else {
  Step '包里没有 hello.impor，跳过冒烟测试'
  $ok = $true
}

Write-Host ''
Write-Host "装好了：Impor $ver → $Dir" -ForegroundColor Green
Write-Host '下一步（新开一个终端）：'
Write-Host '  impor repl                 交互式敲代码'
Write-Host '  impor new hello.impor      新建脚本'
Write-Host '  impor run hello.impor      运行'
Write-Host '  impor help                 全部子命令'
if (-not $ok) { Write-Host '注意：冒烟测试没看到预期输出，请把上面几行发给开发者' -ForegroundColor Yellow }

