# conformance/run_matrix.ps1
#
# 跨端一致性闸门：同一套 cases + 同一套 golden，跑多条后端路径，输出矩阵。
# 目的不是再加功能，而是让每一条被宣称的后端都有自己的验收证据。
#
#   .\run_matrix.ps1                跑全部已接入的路径
#   .\run_matrix.ps1 -Only 06       只跑名字含 06 的用例
#   .\run_matrix.ps1 -Paths imporc  只跑指定路径（imporc / native64）
#
# 已接入：
#   imporc    impor\imporc.exe run <case>        自举编译器（现有 run_native.ps1 的同一套金标准）
#   native64  impor_native.exe run <case>        原生 AOT 后端
#
# 未接入（要接就得先有一条能稳定复现的命令行；没有命令行的"后端"不算通过）：
#   wasm / NVM / cfast / C 转译 / Python 参考实现
#
# 注意：native 后端会把「已生成 …exe」的构建消息写到 stdout。那不是程序输出，
# 比对前必须剔除，否则 156 个用例会被判成 156 个差异（2026-12-18 实测）。

param(
    [string]$Only = "",
    [string[]]$Paths = @("imporc", "imporcli", "n64", "py")
)

$Root = Split-Path -Parent $PSScriptRoot
$CasesDir = Join-Path $Root "conformance\cases"
$GoldenDir = Join-Path $Root "conformance\golden"

# 四个入口，三个真实实现：
#   imporc   自举编译器（Impor 写，C + 随包 tcc）
#   imporcli impor_native.exe（Impor 写的 CLI，内部仍调 imporc —— 与 imporc 同实现，
#            保留它只是为了证明包装层没有改语义，不能当成第二份独立证据）
#   n64      native64.py（Python 写的 x64 发射器，完全不经 C 编译器）
#   py       Python 树遍历解释器（已退役，只作对照）
$Ends = @{
    imporc   = @{ Exe = (Join-Path $Root "impor\imporc.exe"); Args = @("run"); Tail = @(); Cwd = $Root }
    imporcli = @{ Exe = (Join-Path $Root "impor_native.exe"); Args = @("run"); Tail = @("--quiet"); Cwd = $Root }
    n64      = @{ Exe = "python"; Args = @("-m", "impor", "native", "run"); Tail = @(); Cwd = $Root }
    py       = @{ Exe = "python"; Args = @("-m", "impor", "run"); Tail = @(); Cwd = $Root }
}

function Norm([string]$s) {
    if ([string]::IsNullOrEmpty($s)) { return "" }
    return (($s -replace "`r`n", "`n") -replace "`r", "`n")
}

function Strip-BuildBanner([string]$s) {
    ($s -split "`n" | Where-Object { -not ($_ -match "已生成" -and $_.TrimEnd().EndsWith(".exe")) }) -join "`n"
}

$cases = @(Get-ChildItem $CasesDir | Where-Object {
        ($_.PSIsContainer -and (Test-Path (Join-Path $_.FullName "main.impor"))) -or
        ((-not $_.PSIsContainer) -and $_.Extension -eq ".impor")
    } | Sort-Object Name)
if ($Only -ne "") { $cases = @($cases | Where-Object { $_.Name -like "*$Only*" }) }
if ($cases.Count -eq 0) { Write-Host "no cases matched" -ForegroundColor Red; exit 2 }

$summary = @()
foreach ($p in $Paths) {
    $end = $Ends[$p]
    if (-not $end) { Write-Host "unknown path: $p" -ForegroundColor Red; continue }
    if ($end.Exe -eq "python") {
        if (-not (Get-Command python -ErrorAction SilentlyContinue)) { Write-Host "python not found for $p" -ForegroundColor Red; continue }
    }
    elseif (-not (Test-Path $end.Exe)) { Write-Host "missing executable for $p : $($end.Exe)" -ForegroundColor Red; continue }

    Write-Host ("== {0} : {1} cases ==" -f $p, $cases.Count) -ForegroundColor Cyan
    $pass = 0
    $bad = New-Object System.Collections.ArrayList

    foreach ($c in $cases) {
        if ($c.PSIsContainer) { $src = Join-Path $c.FullName "main.impor"; $base = $c.Name }
        else { $src = $c.FullName; $base = [IO.Path]::GetFileNameWithoutExtension($c.Name) }

        $goldenPath = Join-Path $GoldenDir ($base + ".txt")
        $golden = if (Test-Path $goldenPath) { (Norm ([IO.File]::ReadAllText($goldenPath, [Text.Encoding]::UTF8))).TrimEnd("`n") } else { "" }

        # 用 Start-Process + 超时，而不是直接调用：个别用例会读 stdin 或等外部资源，
        # 直接 `&` 调用会把整个闸门挂死（2026-12-18 实跑踩到过）。
        $tmp = Join-Path $env:TEMP ("impor_mx_" + [IO.Path]::GetRandomFileName())
        New-Item -ItemType Directory -Force -Path $tmp | Out-Null
        $outFile = Join-Path $tmp "o.txt"
        try {
            $argv = @($end.Args + $src + $end.Tail) | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
            $psi = @{
                FilePath               = $end.Exe
                ArgumentList           = ($argv -join ' ')
                WorkingDirectory       = $end.Cwd
                NoNewWindow            = $true
                PassThru               = $true
                RedirectStandardOutput = $outFile
                RedirectStandardError  = (Join-Path $tmp "e.txt")
            }
            $proc = Start-Process @psi
            if (-not $proc.WaitForExit(90000)) { $proc.Kill(); [void]$bad.Add($base + " : timeout"); continue }
            $raw = if (Test-Path $outFile) { [IO.File]::ReadAllText($outFile, [Text.Encoding]::UTF8) } else { "" }
        }
        finally { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }

        $out = (Strip-BuildBanner (Norm $raw)).TrimEnd("`n")

        if ($out -eq $golden) { $pass++ }
        else { [void]$bad.Add($base) }
    }

    $summary += [pscustomobject]@{ 路径 = $p; 用例 = $cases.Count; 通过 = $pass; 差异 = $bad.Count }
    if ($bad.Count -gt 0) {
        Write-Host ("  差异 {0} 个：{1}" -f $bad.Count, (($bad | Select-Object -First 12) -join ", ")) -ForegroundColor Yellow
    }
}

$summary | Format-Table -AutoSize
$fail = ($summary | Measure-Object 差异 -Sum).Sum
if ($fail -gt 0) { exit 1 } else { exit 0 }
