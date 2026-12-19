# probe_arith.ps1 —— A 阶段（E1001/E1002/E1012）的参考语义测量
# 每个探针在自举后端与原生 VM 各跑一次，记录 输出 + 退出码，用来定"两侧同码"的目标。
param([string]$RepoRoot = "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0")

$ErrorActionPreference = "Stop"
$imporc = Join-Path $RepoRoot "impor\imporc.exe"
$imp    = Join-Path $RepoRoot "imporc_core\build\imp.exe"
$work   = Join-Path $RepoRoot "_lab\A\w"
if (-not (Test-Path -LiteralPath $work)) { New-Item -ItemType Directory -Path $work | Out-Null }

$cases = @(
  @{ n = "div0";    c = 'print(10 / 0)' },
  @{ n = "mod0";    c = 'print(10 % 0)' },
  @{ n = "fdiv0";   c = 'print(10 // 0)' },
  @{ n = "div0f";   c = 'print(10.0 / 0)' },
  @{ n = "add_str"; c = 'print(1 + "a")' },
  @{ n = "add_str2";c = 'print("a" + 1)' },
  @{ n = "add_bool";c = 'print(true + 1)' },
  @{ n = "add_nil"; c = 'print(nil + 1)' },
  @{ n = "add_list";c = 'print([1] + [2])' },
  @{ n = "mul_str"; c = 'print("a" * 3)' },
  @{ n = "sub_str"; c = 'print("a" - 1)' },
  @{ n = "neg_str"; c = 'var x = "a"
print(-x)' },
  @{ n = "ovf_add"; c = 'print(9223372036854775807 + 1)' },
  @{ n = "ovf_mul"; c = 'print(2147483647 * 2147483647)' },
  @{ n = "cmp_mix"; c = 'print(1 < "a")' },
  @{ n = "pow_neg"; c = 'print(2 ** -1)' },
  @{ n = "ok_div";  c = 'print(10 / 4)' }
)

function Invoke-Timed($exe, [string[]]$argv, [string]$out, [string]$err, [int]$ms = 15000) {
  if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Force }
  if (Test-Path -LiteralPath $err) { Remove-Item -LiteralPath $err -Force }
  $p = Start-Process -FilePath $exe -ArgumentList $argv -WorkingDirectory $work `
                     -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
  if (-not $p.WaitForExit($ms)) { try { $p.Kill() } catch {}; return @{ hang = $true; text = ""; rc = -1 } }
  $t = ""
  if (Test-Path -LiteralPath $out) { $t += (Get-Content -LiteralPath $out -Raw -Encoding UTF8) }
  if (Test-Path -LiteralPath $err) { $t += (Get-Content -LiteralPath $err -Raw -Encoding UTF8) }
  return @{ hang = $false; text = ($t -replace '\s+', ' ').Trim(); rc = $p.ExitCode }
}

$rows = @()
foreach ($c in $cases) {
  $src = "$($c.n).b.impor"; $exe = "$($c.n).b.exe"
  Set-Content -LiteralPath (Join-Path $work $src) -Value $c.c -Encoding UTF8
  if (Test-Path -LiteralPath (Join-Path $work $exe)) { Remove-Item -LiteralPath (Join-Path $work $exe) -Force }
  $b = Invoke-Timed $imporc @("build", $src, "-o", $exe) "$work\$($c.n).bc.out" "$work\$($c.n).bc.err"
  $bRes = @{ stage = "编译期"; text = $b.text; rc = $b.rc }
  if (Test-Path -LiteralPath (Join-Path $work $exe)) {
    $r = Invoke-Timed (Join-Path $work $exe) @() "$work\$($c.n).br.out" "$work\$($c.n).br.err"
    $bRes = @{ stage = "运行期"; text = $r.text; rc = $r.rc; hang = $r.hang }
  }
  $vsrc = "$($c.n).v.impor"
  Set-Content -LiteralPath (Join-Path $work $vsrc) -Value $c.c -Encoding UTF8
  $v = Invoke-Timed $imp @($vsrc) "$work\$($c.n).vr.out" "$work\$($c.n).vr.err"

  $rows += [pscustomobject]@{
    探针 = $c.n
    自举 = if ($bRes.hang) { "卡死" } else { $bRes.text }
    自举rc = $bRes.rc
    VM = if ($v.hang) { "卡死" } else { $v.text }
    VMc = $v.rc
    一致 = if (($bRes.text -eq $v.text) -and ($bRes.rc -eq $v.rc)) { "是" } else { "否" }
  }
  "{0,-8} boot[{1}]={2}" -f $c.n, $bRes.rc, $(if ($bRes.text.Length -gt 60) { $bRes.text.Substring(0,60) } else { $bRes.text })
  "         vm[{0}]={1}" -f $v.rc, $(if ($v.text.Length -gt 60) { $v.text.Substring(0,60) } else { $v.text })
}

$csv = Join-Path $RepoRoot "_lab\A\arith_probe.csv"
$rows | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8
""
"一致 {0}/{1}" -f (@($rows | Where-Object { $_.一致 -eq "是" }).Count), $rows.Count
"CSV: $csv"
