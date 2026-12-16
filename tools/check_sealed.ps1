# check_sealed.ps1 —— sealed 产物的字节级验收
#
# 判据（对应 HOST-POSITIONING.md 的 R1）：
#   1) 产物旁边没有 <产物>.impsrc，也没有同名 .c
#   2) 产物字节里找不到源码的任何一条「整行原文」（去掉首尾空白后 >= 8 字符的行）
#   3) 产物能跑（可选，-RunIt 时检查退出码）
#
# 为什么按「整行」而不是按「关键字」扫：
#   字符串字面量本来就会进产物（print("hello") 里的 hello 必须留着），
#   但 print( 这种语法结构不会进产物。整行比对能把两者分开，不会误报。
#
# 用法：
#   pwsh -File tools/check_sealed.ps1 -Artifact out\hello.exe -Source hello.impor
#   pwsh -File tools/check_sealed.ps1 -Artifact out\hello.exe -Source hello.impor -RunIt
#
# 退出码：0 合格 / 1 不合格

param(
    [Parameter(Mandatory = $true)][string]$Artifact,
    [Parameter(Mandatory = $true)][string]$Source,
    [switch]$RunIt
)

$ErrorActionPreference = 'Stop'
$fail = 0

function Say($ok, $msg) {
    $tag = if ($ok) { 'PASS' } else { 'FAIL' }
    Write-Output ("[{0}] {1}" -f $tag, $msg)
}

if (-not (Test-Path -LiteralPath $Artifact)) {
    Say $false "产物不存在：$Artifact"
    exit 1
}
if (-not (Test-Path -LiteralPath $Source)) {
    Say $false "源码不存在：$Source"
    exit 1
}

# --- 1. 侧车与中间产物 ---
$side = "$Artifact.impsrc"
if (Test-Path -LiteralPath $side) {
    Say $false "产物旁仍有明文源码侧车：$side"
    $fail = 1
} else {
    Say $true "无 .impsrc 侧车"
}

$stem = [IO.Path]::GetFileNameWithoutExtension($Artifact)
$leftoverC = @()
foreach ($c in @("$Artifact.c", "$stem.c", "out2.c")) {
    if (Test-Path -LiteralPath $c) { $leftoverC += $c }
}
if ($leftoverC.Count -gt 0) {
    Say $false ("产物旁仍有转译出的 C 源码：" + ($leftoverC -join ', '))
    $fail = 1
} else {
    Say $true "无生成的 .c 中间文件"
}

# --- 2. 字节扫描：整行原文 ---
$bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Artifact))
$text  = [Text.Encoding]::GetEncoding('latin1').GetString($bytes)

$checked = 0
$hits = @()
foreach ($line in (Get-Content -LiteralPath $Source -Encoding UTF8)) {
    $t = $line.Trim()
    if ($t.Length -lt 8) { continue }
    if ($t.StartsWith('#')) { continue }
    $checked++
    if ($text.IndexOf($t, [StringComparison]::Ordinal) -ge 0) {
        $hits += $t
    }
}

if ($hits.Count -gt 0) {
    Say $false ("产物里出现 {0}/{1} 条源码整行原文，首条：{2}" -f $hits.Count, $checked, $hits[0])
    $fail = 1
} else {
    Say $true ("字节扫描 {0} 条源码行，0 命中（产物 {1:N0} 字节）" -f $checked, $bytes.Length)
}

# --- 3. 能跑 ---
if ($RunIt) {
    $out = & $Artifact 2>&1
    $code = $LASTEXITCODE
    if ($code -eq 0) {
        Say $true ("产物可运行，首行输出：" + (($out | Select-Object -First 1) -join ''))
    } else {
        Say $false "产物运行失败，退出码 $code"
        $fail = 1
    }
}

if ($fail -eq 0) {
    Write-Output "SEALED 验收通过：$Artifact"
} else {
    Write-Output "SEALED 验收未通过：$Artifact"
}
exit $fail
