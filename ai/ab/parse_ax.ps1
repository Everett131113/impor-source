param(
  [Parameter(Mandatory=$true)][string]$AxPath,
  [Parameter(Mandatory=$true)][string]$OutPath,
  [int]$BlockIndex = -1
)

function Unescape-Ax([string]$s) {
  $sb = New-Object System.Text.StringBuilder
  for ($i = 0; $i -lt $s.Length; $i++) {
    $c = $s[$i]
    if ($c -eq '\' -and ($i + 1) -lt $s.Length) {
      $n = $s[$i + 1]
      if ($n -eq 'n') { [void]$sb.Append("`n"); $i++; continue }
      if ($n -eq 'r') { [void]$sb.Append("`r"); $i++; continue }
      if ($n -eq 't') { [void]$sb.Append("`t"); $i++; continue }
      if ($n -eq '"') { [void]$sb.Append('"'); $i++; continue }
      if ($n -eq '\') { [void]$sb.Append('\'); $i++; continue }
    }
    [void]$sb.Append($c)
  }
  return $sb.ToString()
}

$lines = Get-Content -LiteralPath $AxPath
$blocks = New-Object System.Collections.ArrayList
$cur = $null
$pendingNum = $false

foreach ($ln in $lines) {
  if ($ln -match 'button "复制代码"') {
    $cur = New-Object System.Text.StringBuilder
    [void]$blocks.Add($cur)
    $pendingNum = $false
    continue
  }
  $m = [regex]::Match($ln, '^\s*\d+ text, Value: "((?:[^"\\]|\\.)*)"')
  if (-not $m.Success) { continue }
  if ($null -eq $cur) { continue }
  $v = $m.Groups[1].Value
  if ($v -match '^\d{1,4}$') { $pendingNum = $true; continue }
  if ($pendingNum) {
    [void]$cur.Append((Unescape-Ax $v))
    $pendingNum = $false
  }
}

if ($blocks.Count -eq 0) { Write-Output "NOBLOCK"; exit 2 }

$idx = $BlockIndex
if ($idx -lt 0) { $idx = $blocks.Count + $idx }
$text = $blocks[$idx].ToString()
[IO.File]::WriteAllText($OutPath, $text)
Write-Output ("BLOCKS=" + $blocks.Count + " LEN=" + $text.Length)