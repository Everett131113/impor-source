# 把一份 Impor 安装目录打成发布包（zip + sha256）
#   pwsh -File package.ps1 -InterpDir "Impor 5.17.0"
#   pwsh -File package.ps1 -InterpDir "Impor 5.17.0" -OutDir dist
#   pwsh -File package.ps1 -InterpDir "Impor 5.17.0" -NoLib      # 不把 lib 打进去
# 发布脚本 release.ps1 会在回归全绿后调用本脚本。

param(
    [Parameter(Mandatory = $true)][string]$InterpDir,
    [string]$OutDir = "",
    [string]$LibDir = "",
    [switch]$NoLib
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "dist" }
if (-not $LibDir) { $LibDir = Join-Path $root "lib" }

# ---- 不随包发布的条目（只影响生成的 zip，不动源目录）----
# 缓存：任何一层都要清
$cacheDirs = @('__pycache__', '.impor-cache', '.git')
# 目录：备份、旧启动器、上一次的包、临时跑批目录
$junkDirPatterns = @(
    '^dist$',
    '^_run_tmp$',
    '^_backup_',
    '^_旧编辑器启动器_',
    '\.WebView2$'               # 浏览器内核缓存（实测 10.7 MB / 188 个文件，与本包无关）
)
# 文件：实验用可执行、探针脚本、跑批输出
$junkFilePatterns = @(
    '^c\d+_\w+\.exe$',          # c1_basic.exe … c14_set.exe
    '^tb.*\.(exe|c|impor)$',    # tb.c / tb50_c.exe …
    '^out2\.(c|exe)$',
    '^inl1\.exe$',
    '^sl\.exe$',
    '^ut\d?\.txt$',             # ut.txt … ut5.txt
    '^ctypes_out2?\.txt$',
    '^pyt0_run\.txt$',
    '^reg\.txt$',
    '^testout\.txt$',
    '^imporc_args\.txt$',
    '^_typed\.impor$',
    '^_f2\.impor$',
    '^_e_push\.impor$',
    '^_py_restore_\d+\.csv$',
    '^bench_editor_before\.json$',
    '^test_zz\.impor$',
    '^test_params\.iwa$',
    '^t_ext\.csv$',
    '^demo_table\.csv$',
    '^mlp_model\.ia$',
    '^hello\.impor$',
    '^ext_model\.json$'
)

function Test-JunkDir([string]$name) {
    foreach ($p in $junkDirPatterns) { if ($name -match $p) { return $true } }
    return $false
}
function Test-JunkFile([string]$name) {
    foreach ($p in $junkFilePatterns) { if ($name -match $p) { return $true } }
    return $false
}

$src = (Resolve-Path -LiteralPath $InterpDir).Path
$name = Split-Path $src -Leaf
if ($name -notmatch '^Impor (.+)$') {
    Write-Host "目录名不像 Impor 安装目录：$name" -ForegroundColor Red
    exit 1
}
$ver = $Matches[1]
# VERSION 文件是版本号的唯一真源：目录名允许沿用历史（如 "Impor 5.17.0"
# 里装着 5.17.3），包名以 VERSION 为准，避免包名和 impor --version 打架。
$verFile = Join-Path $src "VERSION"
if (Test-Path -LiteralPath $verFile) {
    $vfile = (Get-Content -LiteralPath $verFile -Raw).Trim()
    if ($vfile -and $vfile -ne $ver) {
        Write-Host "版本号：VERSION $vfile（目录名 $ver，按 VERSION 命名）" -ForegroundColor Yellow
        $ver = $vfile
    }
}
$pkgName = "Impor-$ver-Windows-x64.zip"

if (-not (Test-Path -LiteralPath $OutDir)) { New-Item -ItemType Directory -Path $OutDir | Out-Null }
$zipPath = Join-Path $OutDir $pkgName

$stage = Join-Path $env:TEMP ("impor-pkg-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Path $stage | Out-Null
$skipped = 0
try {
    # 纯 PowerShell 复制（不依赖 robocopy 是否在 PATH 里），复制时直接跳过缓存与历史遗留
    Get-ChildItem -LiteralPath $src -Force | ForEach-Object {
        if ($_.PSIsContainer) {
            if ($_.Name -in $cacheDirs -or (Test-JunkDir $_.Name)) { $script:skipped++; return }
        }
        else {
            if (Test-JunkFile $_.Name) { $script:skipped++; return }
        }
        Copy-Item -LiteralPath $_.FullName -Destination $stage -Recurse -Force
    }
    # 深层缓存目录再清一遍（copy 是整目录递过去的）
    Get-ChildItem -LiteralPath $stage -Recurse -Force -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -in $cacheDirs -or $_.Name -like "*.WebView2" } |
        Remove-Item -Recurse -Force -ErrorAction SilentlyContinue

    # ---- 把 ImporWorkAI 库一并放进去：包根多一个 lib\ ----
    if (-not $NoLib) {
        if (Test-Path -LiteralPath $LibDir) {
            $libStage = Join-Path $stage "lib"
            New-Item -ItemType Directory -Path $libStage | Out-Null
            Get-ChildItem -LiteralPath $LibDir -Force | Where-Object { $_.Name -notin $cacheDirs } | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination $libStage -Recurse -Force
            }
            Get-ChildItem -LiteralPath $libStage -Recurse -Force -Directory -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -in $cacheDirs -or $_.Name -like "*.WebView2" } |
                Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
            $libCount = (Get-ChildItem -LiteralPath $libStage -File).Count
            Write-Host "库      ：lib\（$libCount 个文件）"
        }
        else {
            Write-Host "提示：找不到库目录 $LibDir，本次只打解释器" -ForegroundColor Yellow
        }
    }

    $partial = "$zipPath.partial"
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $partial -CompressionLevel Optimal
    Move-Item -LiteralPath $partial -Destination $zipPath -Force
}
finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}

$hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash
"$hash  $pkgName" | Set-Content -LiteralPath "$zipPath.sha256" -Encoding ASCII
$sizeMb = [math]::Round((Get-Item -LiteralPath $zipPath).Length / 1MB, 2)

Write-Host "排除项  ：$skipped 个顶层条目（备份/旧包/实验产物）"
Write-Host "发布包：$zipPath"
Write-Host "大小  ：$sizeMb MB"
Write-Host "SHA256：$hash"