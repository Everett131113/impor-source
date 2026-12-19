# sweep_std_coverage.ps1 —— lib/std 全量覆盖测量
#
# 分三档，档位之间不许混着说：
#   load  : `use <模块>` 能编过（证明它自洽、依赖都在）
#   demo  : 模块自己带 demo()，真跑一次，拿到非空返回值
#   none  : 没有 demo()，只到 load 档，行为没验过
#
# 输出 _lab/cov/coverage.csv 与屏幕汇总。不改仓库里的任何源文件。

param(
    [string]$RepoRoot = (Get-Location).Path,
    [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$imporc = Join-Path $RepoRoot "impor\imporc.exe"
if (-not (Test-Path -LiteralPath $imporc)) { throw "找不到 imporc.exe: $imporc" }
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot "_lab\cov" }
if (-not (Test-Path -LiteralPath $OutDir)) { New-Item -ItemType Directory -Path $OutDir | Out-Null }

# 【为什么要一模块一目录】
# imporc.impor:7817 是 filewrite("out2.c", ccode) —— 中间文件名是写死的，
# 落在**当前工作目录**。两个 build 在同一目录并发跑，就会互相覆盖 out2.c，
# 编出来的 exe 是别人的程序（实测表现为 tree 打印 "D"、textui 打印 "True"）。
# 所以这里每个模块单独一个工作目录，并且只用相对路径调用（32 位 exe 的 argv 走 ANSI，
# 传含中文的绝对路径会乱码成 ��Impor�ļ�）。

$mods = Get-ChildItem (Join-Path $RepoRoot "lib\std\*.impor") |
        ForEach-Object { $_.BaseName } | Sort-Object -Unique

$rows = @()
foreach ($m in $mods) {
    $hasDemo = (Select-String -LiteralPath (Join-Path $RepoRoot "lib\std\$m.impor") `
                               -Pattern '^def demo\(' -Quiet)
    $wd = Join-Path $OutDir "w\$m"
    if (Test-Path -LiteralPath $wd) { Remove-Item -LiteralPath $wd -Recurse -Force }
    New-Item -ItemType Directory -Path $wd -Force | Out-Null
    Copy-Item (Join-Path $RepoRoot "lib\std\*.impor") $wd -Force

    $src = "c_$m.impor"
    $exeName = "c_$m.exe"
    $exe = Join-Path $wd $exeName

    if ($hasDemo) {
        $body = @'
use __MOD__
var r = demo()
print("RETLEN " + str(len(r)))
'@
    } else {
        $body = @'
use __MOD__
print("LOADED")
'@
    }
    $body.Replace('__MOD__', $m) | Set-Content -LiteralPath (Join-Path $wd $src) -Encoding UTF8

    Push-Location -LiteralPath $wd
    try {
        $compileOut = & $imporc "build" $src -o $exeName 2>&1
        $compileOut = $compileOut | Where-Object { $_.ToString().Trim() -ne "" }
        if (-not (Test-Path -LiteralPath $exeName)) {
            Pop-Location
            $rows += [pscustomobject]@{
                module = $m; level = "fail"; detail = (($compileOut -join " ") -replace '\s+',' ').Trim()
            }
            continue
        }
        $runOut = & ".\$exeName" 2>&1
        $ec = $LASTEXITCODE
    } finally {
        if ((Get-Location).Path -eq $wd) { Pop-Location }
    }
    $text = ($runOut -join "`n")

    if (-not $hasDemo) {
        if ($ec -eq 0 -and $text -match 'LOADED') {
            $rows += [pscustomobject]@{ module = $m; level = "load"; detail = "只验了加载，行为未验" }
        } else {
            $rows += [pscustomobject]@{ module = $m; level = "fail"; detail = ("运行时: " + (($text -split "`n")[0])) }
        }
        continue
    }

    if ($ec -eq 0 -and $text -match 'RETLEN (\d+)') {
        $len = $Matches[1]
        if ([int]$len -gt 0) {
            $rows += [pscustomobject]@{ module = $m; level = "demo"; detail = "demo() 返回 $len 项" }
        } else {
            $rows += [pscustomobject]@{ module = $m; level = "fail"; detail = "demo() 返回空" }
        }
    } else {
        $line = ($text -split "`n" | Where-Object { $_ -match '\S' } | Select-Object -First 1)
        $rows += [pscustomobject]@{ module = $m; level = "fail"; detail = $line }
    }
}

$csv = Join-Path $OutDir "coverage.csv"
$rows | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8

$demo = @($rows | Where-Object { $_.level -eq "demo" })
$load = @($rows | Where-Object { $_.level -eq "load" })
$fail = @($rows | Where-Object { $_.level -eq "fail" })

""
"=== lib/std 覆盖 ==="
"总数      {0}" -f $rows.Count
"跑过 demo {0}" -f $demo.Count
"只加载    {0}" -f $load.Count
"失败      {0}" -f $fail.Count
""
if ($demo.Count) { "跑过：" + (($demo | ForEach-Object { $_.module }) -join ", ") }
if ($load.Count) { ""; "只加载：" + (($load | ForEach-Object { $_.module }) -join ", ") }
if ($fail.Count) { ""; "失败："; $fail | ForEach-Object { "  {0,-12} {1}" -f $_.module, $_.detail } }
""
"CSV: $csv"
