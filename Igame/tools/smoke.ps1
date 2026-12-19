Add-Type @"
using System; using System.Runtime.InteropServices;
public class SW { [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); }
"@
[SW]::SetProcessDPIAware() | Out-Null
$pyexe = 'D:\编程软件\python3.11\python.exe'
$py = 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor.py'
$root = 'C:\Users\41482\Desktop\Impor_Master_Files\Igame'
$games = @(
  @('games\ring\game.impor', '雨夜擂台 · 格斗'),
  @('games\moba\game.impor', '雨夜峡谷 · 推塔'),
  @('games\tianwen\game.impor', '观星'),
  @('games\lastwater\game.impor', '涨潮线 · 雨夜'),
  @('games\civ\game.impor', '万世')
)
foreach ($g in $games) {
  $log = Join-Path $env:TEMP ('smoke_' + [IO.Path]::GetFileNameWithoutExtension($g[0]) + '.txt')
  $p = Start-Process -FilePath $pyexe -ArgumentList ('-X utf8 "' + $py + '" run "' + $g[0] + '"') -WorkingDirectory $root -PassThru -RedirectStandardOutput $log -RedirectStandardError ($log + '.err')
  Start-Sleep -Seconds 5
  $alive = -not $p.HasExited
  $err = ''
  if (Test-Path ($log + '.err')) { $err = (Get-Content ($log + '.err') -Raw) }
  if ($null -eq $err) { $err = '' }
  if ($err.Trim().Length -gt 0) { $err = '  错误: ' + ($err -split "`n")[0] }
  "$($g[0]) 存活=$alive$err"
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
  Start-Sleep -Milliseconds 300
}