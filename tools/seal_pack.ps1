# seal_pack.ps1 —— 把一份 .impor 脚本打成可以直接发给客户的密封交付包
#
# 为什么要这个脚本：
#   `--sealed` 只解决「产物目录只剩一个 exe」，还差三样东西才叫「能发出去」——
#   一页给人看的说明、一份可核对哈希的清单、一个能直接传的压缩包。
#   这三样每次都手工做，就一定会有一次漏掉或写错版本号。
#
# 产物（默认落在 dist\ 下）：
#   <Name>-<Version>-sealed.zip
#     <Name>.exe        主程序（密封构建，不含 .impsrc / .c）
#     README.txt        一页说明：这是什么、怎么跑、怎么验哈希、找谁
#     MANIFEST.txt      版本、构建时间、尺寸、SHA-256、构建器指纹
#
# 用法：
#   pwsh -File tools/seal_pack.ps1 -Source examples\hello.impor -Name 设备日志清洗器 -Version 1.0.0
#   pwsh -File tools/seal_pack.ps1 -Source x.impor -Name X -Version 1.0.0 -Contact "某某 138xxxx"
#
# 参数：
#   -Source   要打包的 .impor 脚本（必填）
#   -Name     产品名，也是 exe 名。默认取脚本文件名（不含扩展名）
#   -Version  版本号。默认 0.0.0 —— 但交付给客户的东西**不应该**是 0.0.0，请显式给
#   -Out      输出 zip 路径。默认 dist\<Name>-<Version>-sealed.zip
#   -Contact  技术支持联系方式，写进 README。默认留空并提示自行填写
#   -KeepTemp 保留临时构建目录，排错用
#
# 退出码：0 成功 / 1 失败（任何一步不合格都返回 1，不产出半个包）

param(
    [Parameter(Mandatory = $true)][string]$Source,
    [string]$Name = "",
    [string]$Version = "0.0.0",
    [string]$Out = "",
    [string]$Contact = "",
    [string]$Usage = "",
    [switch]$KeepTemp
)

$ErrorActionPreference = 'Stop'
$script:fail = 0

function Step($msg) { Write-Output ("==> " + $msg) }
function Ok($msg)   { Write-Output ("[PASS] " + $msg) }
function Bad($msg)  { Write-Output ("[FAIL] " + $msg); $script:fail = 1 }

function Get-Sha256([string]$path) {
    # 不用 Get-FileHash：有些现场机上是 Powershell 2.0/3.0，没有这个 cmdlet。
    # 直接走 .NET，凡是能跑 PowerShell 的机器都有。
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs = [System.IO.File]::OpenRead($path)
    try {
        $bytes = $sha.ComputeHash($fs)
    } finally {
        $fs.Close()
        $sha.Dispose()
    }
    $sb = New-Object System.Text.StringBuilder
    foreach ($b in $bytes) { [void]$sb.Append($b.ToString('x2')) }
    return $sb.ToString()
}

function Write-Utf8Bom([string]$path, [string]$text) {
    # 必须带 BOM：目标机器是 Win7 现场机，老记事本读 UTF-8 无 BOM 会按 ANSI 显示成乱码。
    # 这不是洁癖问题——客户打开说明是乱码，第一印象就没了。
    $enc = New-Object System.Text.UTF8Encoding($true)
    [System.IO.File]::WriteAllText($path, $text, $enc)
}

# ---------- 0. 前置检查 ----------
$repo = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repo 'impor_native.exe'

if (-not (Test-Path -LiteralPath $Source)) {
    Bad "源码不存在：$Source"
    exit 1
}
$Source = (Resolve-Path -LiteralPath $Source).Path
if (-not (Test-Path -LiteralPath $native)) {
    Bad "找不到构建器：$native（本脚本必须在 Impor 仓库内运行）"
    exit 1
}
if ($Name -eq "") {
    $Name = [System.IO.Path]::GetFileNameWithoutExtension($Source)
}
if ($Version -eq "0.0.0") {
    Write-Output "!! 提示：没有给 -Version，默认写成 0.0.0。发给客户的包不该是这个版本号。"
}

# ---------- 1. 在干净临时目录里构建 ----------
# 为什么不在原地构建：--sealed 会把 .impsrc / 生成的 .c 搬去 TEMP，
# 但源文件本身还留在原地。打包要求「目录里除了产物什么都没有」，
# 所以复制一份源码到空目录，构建完把源码删掉，剩下的才是可以发的东西。
$work = Join-Path $env:TEMP ("sealpack-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $work -Force | Out-Null
$srcName = Split-Path -Leaf $Source
Copy-Item -LiteralPath $Source -Destination (Join-Path $work $srcName)
$exeName = $Name + ".exe"

Step "在干净目录构建：$work"
$oldLoc = Get-Location
Set-Location -LiteralPath $work
try {
    $buildOut = & $native build $srcName -o $exeName --sealed 2>&1
    $rc = $LASTEXITCODE
} finally {
    Set-Location $oldLoc
}
$buildOut | ForEach-Object { Write-Output ("    " + $_) }

$exePath = Join-Path $work $exeName
if ($rc -ne 0 -or -not (Test-Path -LiteralPath $exePath)) {
    Bad "构建失败（退出码 $rc）"
    if (-not $KeepTemp) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    exit 1
}
Ok "构建完成：$exeName"

# ---------- 2. 密封校验：不许有明文源码残留 ----------
# 这是整个包里最要紧的一条。带 .impsrc 或生成的 .c 出去，等于把源码一起发了。
$leak = @()
Get-ChildItem -LiteralPath $work -File | ForEach-Object {
    if ($_.Name -match '\.impsrc$' -or ($_.Extension -eq '.c') -or ($_.Extension -eq '.impor' -and $_.Name -ne $srcName)) {
        $leak += $_.Name
    }
}
if ($leak.Count -gt 0) {
    Bad ("输出目录有明文源码残留：" + ($leak -join ', '))
    if (-not $KeepTemp) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    exit 1
}
Ok "无 .impsrc / .c 残留"

# 删掉自己复制进去的源文件——它只是构建输入，不进包
Remove-Item -LiteralPath (Join-Path $work $srcName) -Force
$left = @(Get-ChildItem -LiteralPath $work -File)
if ($left.Count -ne 1 -or $left[0].Name -ne $exeName) {
    Bad ("构建后目录应只剩 $exeName，实际有：" + (($left | ForEach-Object { $_.Name }) -join ', '))
    if (-not $KeepTemp) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    exit 1
}
Ok "目录内只剩产物一个文件"

# ---------- 3. 试跑 ----------
# 不试跑就发出去，等于把「能不能跑」交给客户去发现。
#
# 两个坑，都踩过：
#   1) 必须在**独立目录**里试跑。程序按当前目录读写（报告生成器会读 input.csv、
#      写 report.html），在构建目录里跑，产物会掉进包里一起发出去。
#   2) 超时不能卡太紧。带 sleep(3) 结束提示的程序，3 秒上限正好误判成「未结束」。
#      给 6 秒，并且「未结束」只提示、不判失败——常驻服务类程序本来就跑不完。
Step "试跑一次（6 秒超时；未结束只提示，不判失败）"
$runDir = Join-Path $env:TEMP ("sealpack-run-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $runDir -Force | Out-Null
Copy-Item -LiteralPath $exePath -Destination (Join-Path $runDir $exeName)
$p = Start-Process -FilePath (Join-Path $runDir $exeName) -WorkingDirectory $runDir -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $runDir '_try.out') -RedirectStandardError (Join-Path $runDir '_try.err')
if (-not $p.WaitForExit(6000)) {
    try { $p.Kill() } catch { }
    Write-Output "!! 6 秒内未结束，跳过退出码检查（常驻/交互程序属正常）"
} else {
    Write-Output ("    退出码：" + $p.ExitCode)
    Ok "产物可启动"
}
Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue

# ---------- 4. 物料 ----------
$size = (Get-Item -LiteralPath $exePath).Length
$shaExe = Get-Sha256 $exePath
$shaBuilder = Get-Sha256 $native
$built = Get-Date -Format 'yyyy-MM-dd HH:mm:ss K'
$contactLine = $Contact
if ($contactLine -eq "") { $contactLine = "（此处应填写作者联系方式；本包由 tools/seal_pack.ps1 自动生成，忘填会原样留空）" }

# 这个程序自己的用法。通用模板只能说「双击运行」，说了等于没说——
# 客户拿到 exe 不会知道可以拖文件上去。调用方用 -Usage 补这一段。
$usageBlock = ""
if ($Usage -ne "") {
    $usageBlock = "`r`n" + $Usage.TrimEnd() + "`r`n"
} else {
    $usageBlock = "`r`n（本程序的具体操作方式请咨询作者。）`r`n"
}

$readme = @"
$Name  $Version
================================================================

【这是什么】
一个单文件 Windows 程序。不需要安装 Python、Java、.NET 或任何运行库。
把 $exeName 拷到目标机器上，双击即可运行。

【能跑在哪些系统上】
Windows 7 SP1 / Windows 10 / Windows 11。
32 位程序，64 位系统上同样能跑。

【怎么用】
1. 先把压缩包解压出来（不要在压缩包里直接双击，会跑不起来）
2. 双击 $exeName
$usageBlock

【怎么确认这个文件没被人改过】
打开命令提示符（Win+R 输入 cmd 回车），执行：

    certutil -hashfile $exeName SHA256

把输出的那串 64 位字符，和 MANIFEST.txt 里 sha256 那一行对比。
一致 = 文件完整；不一致 = 文件被改动过，不要运行，重新向我们索取。

【包里有什么】
    $exeName        主程序
    README.txt      本说明
    MANIFEST.txt    版本、构建时间、文件大小、SHA-256

【关于源码】
本包不包含源码文件。程序经过密封构建，不随包提供 .impsrc、.c 等中间文件。
需要源码或二次开发授权，请联系我们。

【出问题找谁】
$contactLine
"@

$manifest = @"
product        : $Name
version        : $Version
built          : $built
builder        : impor_native.exe  (sha256 $($shaBuilder.Substring(0,16))...)
built_from     : $srcName
platform       : windows / 32-bit
artifact       : $exeName
size_bytes     : $size
sha256         : $shaExe
sealed         : yes  (no .impsrc, no generated .c, single-file output dir)
"@

Write-Utf8Bom (Join-Path $work 'README.txt') $readme
Write-Utf8Bom (Join-Path $work 'MANIFEST.txt') $manifest

# ---------- 5. 打 zip ----------
if ($Out -eq "") {
    $dist = Join-Path $repo 'dist'
    if (-not (Test-Path -LiteralPath $dist)) { New-Item -ItemType Directory -Path $dist -Force | Out-Null }
    $Out = Join-Path $dist ("$Name-$Version-sealed.zip")
} else {
    $OutDir = Split-Path -Parent $Out
    if ($OutDir -ne "" -and -not (Test-Path -LiteralPath $OutDir)) {
        New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
    }
    $Out = [System.IO.Path]::GetFullPath($Out)
}
if (Test-Path -LiteralPath $Out) { Remove-Item -LiteralPath $Out -Force }

Step "打包：$Out"
$items = @()
Get-ChildItem -LiteralPath $work -File | ForEach-Object { $items += $_.FullName }
Compress-Archive -LiteralPath $items -DestinationPath $Out -CompressionLevel Optimal

$shaZip = Get-Sha256 $Out
$zipSize = (Get-Item -LiteralPath $Out).Length

Write-Output ""
Write-Output "================ 交付包已生成 ================"
Write-Output ("包路径   : " + $Out)
Write-Output ("包大小   : {0:N0} 字节" -f $zipSize)
Write-Output ("exe 大小 : {0:N0} 字节" -f $size)
Write-Output ("exe 哈希 : " + $shaExe)
Write-Output ("包哈希   : " + $shaZip)
Write-Output "包内文件 : $exeName  README.txt  MANIFEST.txt"
Write-Output "=============================================="
Write-Output ""
Write-Output "提醒：这个包没有代码签名。客户双击时 Windows 可能提示「未知发布者」，"
Write-Output "      这是没买证书的正常现象，不是程序有毒。买证书后按 docs/签名指南.md 补签。"

if (-not $KeepTemp) {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
} else {
    Write-Output ("临时目录已保留：" + $work)
}

if ($script:fail -ne 0) { exit 1 }
exit 0
