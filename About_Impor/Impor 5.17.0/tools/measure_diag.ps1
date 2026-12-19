# tools/measure_diag.ps1 —— 改动前/后的诊断能力实测（2026-12-19）
# 同一份语料对打两个二进制，全部走**默认命令行**（不加 --diag），
# 比的是用户/AI 实际看到的东西，不是只有测试会用的开关。
$ErrorActionPreference='Stop'
$T=Split-Path -Parent $PSScriptRoot
$new=Join-Path $T 'imporc_core\build\imp.exe'
$base=Join-Path $T 'imporc_core\build\imp_baseline_20261219.exe'
$utf8=[Text.UTF8Encoding]::new($false)
$dir=Join-Path $T 'conformance\diag'
$tmp=Join-Path $env:TEMP ('measure_diag_'+[Guid]::NewGuid().ToString('N').Substring(0,6))
New-Item -ItemType Directory -Force $tmp|Out-Null

$cases=@()
foreach($f in Get-ChildItem $dir -Filter *.json | Sort-Object Name){ $cases += ([IO.File]::ReadAllText($f.FullName,$utf8)|ConvertFrom-Json) }

function RunOne($exe,$src){
    [IO.File]::WriteAllText("$tmp\c.impor",$src,$utf8)
    $p=Start-Process -FilePath $exe -ArgumentList @("$tmp\c.impor") -NoNewWindow -PassThru -RedirectStandardOutput "$tmp\o.txt" -RedirectStandardError "$tmp\e.txt"
    [void]$p.WaitForExit(20000)
    return [pscustomobject]@{ exit=$p.ExitCode; out=([IO.File]::ReadAllText("$tmp\o.txt",$utf8)) }
}

$s=[ordered]@{
    cases=0
    code_tag_new=0;   code_tag_base=0
    sixpart_new=0;    sixpart_base=0
    multi_new=0;      multi_base=0
    chars_new=0;      chars_base=0
}
$detail=@()
foreach($c in $cases){
    $s.cases++
    $rn=RunOne $new  $c.src
    $rb=RunOne $base $c.src
    if($rn.out -match '\[E\d{4}\]'){ $s.code_tag_new++ }
    if($rb.out -match '\[E\d{4}\]'){ $s.code_tag_base++ }
    if($rn.out.Contains('为什么') -and $rn.out.Contains('修复') -and $rn.out.Contains('docs/errors.md')){ $s.sixpart_new++ }
    if($rb.out.Contains('为什么') -and $rb.out.Contains('修复') -and $rb.out.Contains('docs/errors.md')){ $s.sixpart_base++ }
    $cn = if($rn.out -match '共 (\d+) 条'){ [int]$Matches[1] } elseif($rn.out -match '\[E\d{4}\]'){ 1 } else { 0 }
    $cb = if($rb.out -match '\[E\d{4}\]'){ 1 } else { 0 }
    if($cn -ge 2){ $s.multi_new++ }
    if($cb -ge 2){ $s.multi_base++ }
    $s.chars_new += $rn.out.Length; $s.chars_base += $rb.out.Length
    if($cn -ne $cb){ $detail += ("{0}: base={1} new={2}" -f $c.name,$cb,$cn) }
}
$s
'--- 条数不同的用例 ---'
$detail
Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
