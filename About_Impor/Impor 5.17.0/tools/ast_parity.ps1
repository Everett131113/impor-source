<#
ast_parity.ps1 —— 两条执行路径等价性检查

对 tests\ast\ 下每一对 <名字>.impor / <名字>.json：
  1. 用 imp.exe 跑源码，拿 stdout 当**预言机**（oracle）
  2. 用 imp.exe --ast 跑 JSON AST
  3. 两者 stdout 必须逐字节相同，退出码都必须是 0

这不是"再看一遍文档说它们一样"，是把同一条逻辑用两种入口各跑一次、比字节。
JSON 侧是手写的受约束节点，源码侧是人类写法——两条路径共用的只有编译后端和 VM。

用法：
  .\tools\ast_parity.ps1                    # 默认 build\imp.exe
  .\tools\ast_parity.ps1 -ImpExe <path>     # 指定别的 imp.exe（例如 32 位基线）

退出码：0 = 全部一致；1 = 有差异（会打印差异明细）。
#>
[CmdletBinding()]
param(
    [string]$ImpExe = 'imporc_core\build\imp.exe',
    [string]$CaseDir = 'tests\ast'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not [IO.Path]::IsPathRooted($ImpExe)) { $ImpExe = Join-Path $root $ImpExe }
if (-not (Test-Path -LiteralPath $ImpExe)) { throw "找不到 imp.exe：$ImpExe" }
if (-not [IO.Path]::IsPathRooted($CaseDir)) { $CaseDir = Join-Path $root $CaseDir }

$cases = Get-ChildItem -LiteralPath $CaseDir -Filter '*.json' | Sort-Object Name
if ($cases.Count -eq 0) { throw "$CaseDir 下没有 .json 用例" }

$fail = 0
$rows = @()

foreach ($json in $cases) {
    $name = [IO.Path]::GetFileNameWithoutExtension($json.Name)
    $src = Join-Path $CaseDir ($name + '.impor')
    if (-not (Test-Path -LiteralPath $src)) { throw "用例 $name 缺少同名 .impor 源文件（它是对照基线）" }

    $srcOut = [IO.Path]::GetTempFileName()
    $astOut = [IO.Path]::GetTempFileName()
    & $ImpExe $src  *> $srcOut; $srcCode = $LASTEXITCODE
    & $ImpExe '--ast' $json.FullName *> $astOut; $astCode = $LASTEXITCODE

    $a = [IO.File]::ReadAllText($srcOut)
    $b = [IO.File]::ReadAllText($astOut)
    $same = ($a -ceq $b) -and ($srcCode -eq 0) -and ($astCode -eq 0)

    if ($same) {
        $rows += [pscustomobject]@{ 用例 = $name; 一致 = '是'; 源码退出 = $srcCode; AST退出 = $astCode; 输出行数 = ($b -split "`n").Count - 1 }
    } else {
        $fail++
        $rows += [pscustomobject]@{ 用例 = $name; 一致 = '否'; 源码退出 = $srcCode; AST退出 = $astCode; 输出行数 = '-' }
        Write-Host "[!] $name 不一致" -ForegroundColor Red
        Write-Host "    源码输出：" -NoNewline; Write-Host ($a.Trim())
        Write-Host "    AST  输出：" -NoNewline; Write-Host ($b.Trim())
    }
    Remove-Item -LiteralPath $srcOut, $astOut -Force
}

$rows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host

if ($fail -eq 0) {
    Write-Host ("两条路径逐字节一致：{0}/{0} 个用例（源码为预言机）" -f $cases.Count) -ForegroundColor Green
    exit 0
} else {
    Write-Host ("有 {0} 个用例不一致" -f $fail) -ForegroundColor Red
    exit 1
}
