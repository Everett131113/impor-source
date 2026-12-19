# 把 Igame 的游戏入口编译成 Python（输出到 build\py），配合 tools\run_py.ps1 使用。
# 用法：pwsh -File tools\build_py.ps1           全部
#      pwsh -File tools\build_py.ps1 civ tianwen  只编指定的
param([string[]]$only)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$pyexe = 'D:\编程软件\python3.11\python.exe'
$impor = 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor.py'
$outDir = Join-Path $root 'build\py'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# 入口例外：目录名 → 入口文件（其余都是 game.impor）
$special = @{
    'lasttrain' = 'lasttrain.impor'
    'lifetree'  = 'native.impor'
    'night'     = 'night.impor'
}

$targets = @()
foreach ($d in Get-ChildItem (Join-Path $root 'games') -Directory) {
    $entry = 'game.impor'
    if ($special.ContainsKey($d.Name)) { $entry = $special[$d.Name] }
    $src = Join-Path $d.FullName $entry
    if (Test-Path $src) {
        $targets += [pscustomobject]@{ Name = $d.Name; Src = $src; Out = (Join-Path $outDir ($d.Name + '_' + [IO.Path]::GetFileNameWithoutExtension($entry) + '.py')) }
    }
}
if ($only.Count -gt 0) { $targets = $targets | Where-Object { $only -contains $_.Name } }

$ok = 0; $fail = 0
foreach ($t in $targets) {
    $rel = [IO.Path]::GetRelativePath($root, $t.Src)
    $relOut = [IO.Path]::GetRelativePath($root, $t.Out)
    $out = & $pyexe -X utf8 $impor compile $rel -o $relOut 2>&1
    if ($LASTEXITCODE -eq 0 -and (Test-Path $t.Out)) {
        $ok++
        Write-Output ("OK   " + $t.Name)
    } else {
        $fail++
        Write-Output ("FAIL " + $t.Name + " :: " + (($out | Select-Object -Last 1) -join ' '))
    }
}
Write-Output ("编译完成：成功 $ok，失败 $fail，输出目录 build\py")