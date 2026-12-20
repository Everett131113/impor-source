# 生成干净发行包：只收「别人拿到就能跑」的文件，产出一个 zip。
# 用法（在发行树根目录）：pwsh -File tools\make_dist.ps1
# 验收：解压到空目录后 .\impor.cmd run hello.impor 一次通过。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$ver  = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
if (-not $ver) { $ver = '5.17.15' }
$name = "Impor-$ver-clean-x64"
$outDir = Join-Path $root 'dist'
$stage  = Join-Path $outDir $name
$zip    = Join-Path $outDir "$name.zip"

# 允许进包的东西：每一条都是「跑起来必需」或「看文档必需」，其余一律不进。
$files = @(
    'impor_native.exe',
    'impor\imporc.exe',
    'impor\imporc.exe.impsrc',
    'impor\c_runtime.c',
    'LICENSE',
    'README.md',
    'START_HERE.txt',
    'SBOM.json',
    'VERSION',
    'CHANGELOG.md'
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
}

# 入口壳：双击或 .\impor.cmd 都能用；裸 x.impor 等价于 run x.impor
$wrapper = @'
@echo off
setlocal
set "HERE=%~dp0"
if /i "%~x1"==".impor" (
  "%HERE%impor_native.exe" run %*
) else (
  "%HERE%impor_native.exe" %*
)
exit /b %errorlevel%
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

$zipMB = [math]::Round((Get-Item $zip).Length/1MB, 2)
"包目录: $stage"
"zip    : $zip  ($zipMB MB)"
"条目数 : $($all.Count + 1)"
