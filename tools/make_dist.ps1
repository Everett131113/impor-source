# 生成干净发行包：只收「别人拿到就能跑」的文件，产出一个 zip。
# 用法（在发行树根目录）：pwsh -File tools\make_dist.ps1
# 验收：解压到空目录后 .\impor.cmd run hello.impor 一次通过。
#
# 5.18（G3）：包名改成 install.ps1 真正找的那个形状 —— Impor-<版本>-Windows-x64.zip。
# 之前叫 -clean-x64，而 install.ps1 的 AssetRe 要 -Windows-x64，两边对不上，
# 等于"能打包但装不上"。同时产出 .sha256，install.ps1 的校验才有东西可校。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$ver  = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
if (-not $ver) { $ver = '5.18.0-beta' }
$name = "Impor-$ver-Windows-x64"
$outDir = Join-Path $root 'dist'
$stage  = Join-Path $outDir $name
$zip    = Join-Path $outDir "$name.zip"

# 允许进包的东西：每一条都是「跑起来必需」或「看文档必需」，其余一律不进。
$files = @(
    'impor_native.exe',
    'impor\imporc.exe',
    'impor\imporc.exe.impsrc',
    'impor\c_runtime.c',
    # 5.18.0-beta：包里没有 tcc\win64\tcc.exe，只带 win32 那两个。若哪天按 exe 目录
    # 找不到 tcc，编译链会回落到 bootstrap\cc64.bat —— 包里没有它就会拼出一条
    # 不存在的路径，报「The system cannot find the path specified」。带上它当保险。
    'bootstrap\cc64.bat',
    'LICENSE',
    'README.md',
    'START_HERE.txt',
    'SBOM.json',
    'VERSION',
    'CHANGELOG.md',
    # 5.18（G6）：.impor 文件关联靠这两样，缺了它们装完双击还是白图标
    'impor-lang.ico',
    'tools\register-impor-filetype.ps1',
    'install.ps1'
)
$dirs = @(
    'impor\tcc',
    'impor\std',
    'bindings\socket',
    'lib\std',
    'templates',
    'ai',
    'include',
    'conformance\cases',
    'vscode-impor'
)
# 单文件成品：拷过去双击就能开网页（SQLite 用系统自带 winsqlite3.dll）
$files += @(
    'apps\impor_studio\impor_studio.exe',
    'apps\impor_studio\README.md',
    'apps\impor_studio\.impor\ffi_allow.json'
)

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

$copied = 0
foreach ($f in $files) {
    $src = Join-Path $root $f
    if (Test-Path -LiteralPath $src) {
        $dst = Join-Path $stage $f
        New-Item -ItemType Directory -Path (Split-Path -Parent $dst) -Force | Out-Null
        Copy-Item -LiteralPath $src -Destination $dst -Force
        $copied++
    } else {
        Write-Warning "缺文件，跳过：$f"
    }
}
foreach ($d in $dirs) {
    $src = Join-Path $root $d
    if (Test-Path -LiteralPath $src) {
        Copy-Item -LiteralPath $src -Destination (Join-Path $stage $d) -Recurse -Force
        $copied++
    } else {
        Write-Warning "缺目录，跳过：$d"
    }
}

# 文档只带顶层 *.md（设计稿与修复记录的深目录不进包）
$docSrc = Join-Path $root 'docs'
if (Test-Path -LiteralPath $docSrc) {
    $docDst = Join-Path $stage 'docs'
    New-Item -ItemType Directory -Path $docDst -Force | Out-Null
    Get-ChildItem -LiteralPath $docSrc -File -Filter *.md | Copy-Item -Destination $docDst -Force
Get-ChildItem -LiteralPath $docSrc -File -Filter *.txt | Copy-Item -Destination $docDst -Force
}

# 入口壳：双击或 .\impor.cmd 都能用；裸 x.impor 等价于 run x.impor
$wrapper = @'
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
    "%HERE%..\..\toolchains\w64devkit\bin\gcc.exe"
  ) do if not defined IMPOR_CC if exist %%D set "IMPOR_CC=%%~D"
)
rem pkg aliases: native CLI only knows "pkg <sub>", map the common spellings
if /i "%~1"=="installed" ( "%HERE%impor_native.exe" pkg list & exit /b %errorlevel% )
if /i "%~1"=="install"   ( "%HERE%impor_native.exe" pkg install %2 & exit /b %errorlevel% )
if /i "%~1"=="remove"    ( "%HERE%impor_native.exe" pkg remove %2 & exit /b %errorlevel% )
if /i "%~1"=="uninstall" ( "%HERE%impor_native.exe" pkg remove %2 & exit /b %errorlevel% )
if /i "%~x1"==".impor" (
  "%HERE%impor_native.exe" run %*
) else (
  "%HERE%impor_native.exe" %*
)
set "RC=%errorlevel%"
if not "%RC%"=="0" if not defined IMPOR_CC (
  echo [hint] no C compiler found - looked in impor\tcc\win32 and toolchains\w64devkit
  echo        this package ships tcc at impor\tcc\win32\x86_64-win32-tcc.exe; if it is missing,
  echo        unzip w64devkit beside this folder, or: set IMPOR_CC=D:\path\to\gcc.exe
)
exit /b %RC%
'@
Set-Content -LiteralPath (Join-Path $stage 'impor.cmd') -Value $wrapper -Encoding ASCII

# 冒烟用例：解压后第一个能跑的东西
Set-Content -LiteralPath (Join-Path $stage 'hello.impor') -Value 'print("你好, Impor")' -Encoding UTF8

# 清单
$all = Get-ChildItem -LiteralPath $stage -Recurse -File
$sum = ($all | Measure-Object Length -Sum).Sum
$manifest = @()
$manifest += "Impor $ver · clean dist"
$manifest += "生成时间: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
$manifest += "条目数: $($all.Count)   未压缩: $([math]::Round($sum/1MB,2)) MB"
$manifest += "----"
$manifest += ($all | Sort-Object FullName | ForEach-Object {
    $rel = $_.FullName.Substring($stage.Length + 1)
    "{0,-46} {1,9:N0}" -f $rel, $_.Length
})
Set-Content -LiteralPath (Join-Path $stage 'MANIFEST.txt') -Value $manifest -Encoding UTF8

if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal

# 5.18（G3）：产出 .sha256，install.ps1 下载后才有东西可校验。
# 格式沿用 sha256sum：`<HASH>  <文件名>`，install.ps1 会在整行里挑 64 位十六进制。
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
$shaFile = "$zip.sha256"
Set-Content -LiteralPath $shaFile -Value ("{0}  {1}" -f $hash, (Split-Path $zip -Leaf)) -Encoding ASCII

$zipMB = [math]::Round((Get-Item $zip).Length/1MB, 2)
"包目录: $stage"
"zip    : $zip  ($zipMB MB)"
"sha256 : $hash"
"条目数 : $($all.Count + 1)"

