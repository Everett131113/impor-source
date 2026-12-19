# conformance/run_native.ps1
#
# Golden-based conformance runner. No Python at check time, and no Python at
# golden-update time either.
#
#   .\run_native.ps1                 check all cases against conformance/golden
#   .\run_native.ps1 -UpdateGolden   regenerate golden by two-compiler agreement
#   .\run_native.ps1 -Only 05        only cases whose name contains "05"
#
# Each case is built by impor/imporc.exe (native PE, no CPython) and the
# resulting exe is run; stdout is compared byte by byte with golden/<case>.txt
#
# -UpdateGolden no longer calls the Python reference interpreter. It rebuilds
# stage2 from bootstrap\imporc.impor using stage1 (impor\imporc.exe), compiles
# every case with BOTH compilers, and writes the golden only when the two
# outputs agree byte for byte. This is the standard bootstrap self-check: it
# catches any divergence a rebuild introduces. What it cannot catch is a bug
# that has existed identically in both stages since before the reference was
# retired -- that is the price every self-hosting language pays, and the reason
# a newly written golden is still read by a human before it gets committed.

param(
    [switch]$UpdateGolden,
    [string]$Only = ""
)

$Root = Split-Path -Parent $PSScriptRoot
$CasesDir = Join-Path $Root "conformance\cases"
$GoldenDir = Join-Path $Root "conformance\golden"
$Imporc = Join-Path $Root "impor\imporc.exe"

# Cases where the Python reference itself is broken, so its stdout cannot be
# the golden. For these the native output is the golden, and the reason is
# recorded in conformance/golden/README.md. Never add a case here to hide a
# real imporc bug -- only when the reference is demonstrably wrong.
$RefDefects = @()
# 5.17.7: this list is empty on purpose. Its only entry, 100_in_operator, was
# never a defect in the reference -- that interpreter's run path defaulted to
# the in-memory native tier (cli._mem_run -> native64.run_source_in_memory), and
# that tier's _emit_binop had no fallback branch: an unrecognised operator fell
# through to `_store_to(dst, T_R10)` and stored the LEFT operand as the result,
# so `2 in a` printed 2 and `"x" in d` printed a heap pointer. Fixed in
# native64.py (raises BackendError, _mem_run then falls back to the full
# backend), so the reference and imporc agree on all four cases.

if (-not (Test-Path $Imporc)) { Write-Host "imporc.exe not found: $Imporc" -ForegroundColor Red; exit 2 }
New-Item -ItemType Directory -Force -Path $GoldenDir | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding($false)

function NormLF([string]$s) {
    if ([string]::IsNullOrEmpty($s)) { return "" }
    return ($s -replace "`r`n", "`n") -replace "`r", "`n"
}

# A case is either a single NNN_name.impor file, or a directory NN_name/ holding
# main.impor plus any number of module files. Directory cases exist because
# `import` / `from ... import` are real language behaviour and cannot be tested
# inside one file. The golden name is always <case base name>.txt either way.
$cases = @(Get-ChildItem $CasesDir | Where-Object {
        ($_.PSIsContainer -and (Test-Path (Join-Path $_.FullName "main.impor"))) -or
        ((-not $_.PSIsContainer) -and $_.Extension -eq ".impor")
    } | Sort-Object Name)
if ($Only -ne "") { $cases = @($cases | Where-Object { $_.Name -like "*$Only*" }) }
if ($cases.Count -eq 0) { Write-Host "no cases matched" -ForegroundColor Red; exit 2 }

if ($UpdateGolden) {
    Write-Host ("golden mode: " + $cases.Count + " cases, two-compiler agreement, no python") -ForegroundColor Cyan
    # stage2 MUST live next to impor\tcc\ -- imporc resolves its C compiler
    # relative to its own directory, not to the working directory. Putting it
    # in %TEMP% makes every build fail with "fileread: cannot open file".
    $Stage2 = Join-Path $Root "impor\imporc_stage2.exe"
    if ((Test-Path $Stage2) -and ((Get-Item $Stage2).Length -gt 100000)) {
        Write-Host ("  reusing existing stage2, " + (Get-Item $Stage2).Length + " B") -ForegroundColor Cyan
    } else {
        Remove-Item $Stage2 -Force -ErrorAction SilentlyContinue
        Write-Host "  rebuilding stage2 from bootstrap\imporc.impor (about 4 minutes)..." -ForegroundColor Cyan
        & $Imporc build (Join-Path $Root "bootstrap\imporc.impor") -o $Stage2
        if (-not (Test-Path $Stage2)) {
            Write-Host "  stage2 build failed, golden NOT updated" -ForegroundColor Red
            exit 2
        }
        Write-Host ("  stage2 ok, " + (Get-Item $Stage2).Length + " B") -ForegroundColor Cyan
    }
} else {
    Write-Host ("check mode: " + $cases.Count + " cases, no python involved") -ForegroundColor Cyan
}

$pass = 0
$bad = New-Object System.Collections.ArrayList

foreach ($c in $cases) {
    if ($c.PSIsContainer) { $base = $c.Name } else { $base = [IO.Path]::GetFileNameWithoutExtension($c.Name) }
    $gold = Join-Path $GoldenDir ($base + ".txt")
    $tmp = Join-Path $env:TEMP ("impor_g_" + $base)
    if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }
    New-Item -ItemType Directory -Force -Path $tmp | Out-Null
    $errFile = Join-Path $tmp "e.txt"
    $outFile = Join-Path $tmp "o.txt"

    # ---- step 1: build with imporc (native, no python) and run ----
    $lc = Join-Path $tmp "main.impor"
    if ($c.PSIsContainer) {
        Copy-Item (Join-Path $c.FullName "*") $tmp -Recurse -Force
    } else {
        Copy-Item $c.FullName $lc -Force
    }
    $exe = Join-Path $tmp "out.exe"
    [IO.File]::WriteAllText((Join-Path $tmp "imporc_args.txt"), ('build "' + $lc + '" -o "' + $exe + '"'), $utf8)
    $b = Start-Process -FilePath $Imporc -WorkingDirectory $tmp -NoNewWindow -PassThru `
        -RedirectStandardOutput (Join-Path $tmp "bo.txt") -RedirectStandardError (Join-Path $tmp "be.txt")
    if (-not $b.WaitForExit(240000)) { $b.Kill(); [void]$bad.Add("$base : imporc timeout"); continue }
    if (-not (Test-Path $exe)) { [void]$bad.Add("$base : imporc produced no exe"); continue }

    $r = Start-Process -FilePath $exe -WorkingDirectory $Root -NoNewWindow -PassThru `
        -RedirectStandardOutput $outFile -RedirectStandardError $errFile
    if (-not $r.WaitForExit(60000)) { $r.Kill(); [void]$bad.Add("$base : run timeout"); continue }
    $got = NormLF ([IO.File]::ReadAllText($outFile))

    # ---- step 2: golden (two-compiler agreement, no Python) ----
    if ($UpdateGolden) {
        # stage2 compiles the same case with the same argument file; both outputs
        # must agree byte for byte before anything is written.
        $exe2 = Join-Path $tmp "out2.exe"
        [IO.File]::WriteAllText((Join-Path $tmp "imporc_args.txt"), ('build "' + $lc + '" -o "' + $exe2 + '"'), $utf8)
        $b2 = Start-Process -FilePath $Stage2 -WorkingDirectory $tmp -NoNewWindow -PassThru `
            -RedirectStandardOutput (Join-Path $tmp "bo2.txt") -RedirectStandardError (Join-Path $tmp "be2.txt")
        if (-not $b2.WaitForExit(240000)) { $b2.Kill(); [void]$bad.Add("$base : stage2 timeout"); continue }
        if (-not (Test-Path $exe2)) { [void]$bad.Add("$base : stage2 produced no exe"); continue }
        $r2 = Start-Process -FilePath $exe2 -WorkingDirectory $Root -NoNewWindow -PassThru `
            -RedirectStandardOutput (Join-Path $tmp "o2.txt") -RedirectStandardError (Join-Path $tmp "e2.txt")
        if (-not $r2.WaitForExit(60000)) { $r2.Kill(); [void]$bad.Add("$base : stage2 run timeout"); continue }
        $got2 = NormLF ([IO.File]::ReadAllText((Join-Path $tmp "o2.txt")))

        if ($got2 -ne $got) {
            [void]$bad.Add("$base : stage1 / stage2 disagree, golden NOT written")
            continue
        }
        [IO.File]::WriteAllText($gold, $got, $utf8)
        if ($RefDefects -contains $base) {
            Write-Host ("  [ref-defect] " + $base + " : golden taken from native") -ForegroundColor Yellow
        }
    }

    if (-not (Test-Path $gold)) { [void]$bad.Add("$base : golden missing"); continue }

    # ---- step 3: compare ----
    # Windows PowerShell 5.1 sometimes hands back a null ExitCode even after
    # WaitForExit; treat that as "unknown" instead of a failure.
    $rc = $r.ExitCode
    if ($null -eq $rc) { $r.Refresh(); $rc = $r.ExitCode }
    $exp = NormLF ([IO.File]::ReadAllText($gold))
    $ok = ($got -eq $exp)
    if ($null -ne $rc) { $ok = $ok -and ($rc -eq 0) }
    if ($ok) {
        $pass++
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        [void]$bad.Add("$base : rc=$rc output mismatch")
    }
}

# ---- error cases: compilation must FAIL with the expected diagnostics ----
# cases\   只放"应当成功"的用例（比 stdout）
# errors\  放"应当编译失败"的用例（比 rc 与报错文案），期望写在同名 .expect
#          格式：rc=nonzero 或 rc=<数字>，must=<子串>，mustnot=<子串>，# 开头是注释
$ErrDir = Join-Path $Root "conformance\errors"
$errCases = @()
if ((Test-Path $ErrDir) -and -not $UpdateGolden) {
    $errCases = @(Get-ChildItem $ErrDir -Filter *.impor | Sort-Object Name)
    if ($Only -ne "") { $errCases = @($errCases | Where-Object { $_.Name -like "*$Only*" }) }
}
if ($errCases.Count -gt 0) {
    Write-Host ("error cases: " + $errCases.Count + " (must fail to compile)") -ForegroundColor Cyan
}
foreach ($c in $errCases) {
    $ebase = [IO.Path]::GetFileNameWithoutExtension($c.Name)
    $expFile = Join-Path $ErrDir ($ebase + ".expect")
    if (-not (Test-Path $expFile)) { [void]$bad.Add("$ebase : .expect missing"); continue }

    $wantRc = "nonzero"
    $mustList = New-Object System.Collections.ArrayList
    $mustNotList = New-Object System.Collections.ArrayList
    foreach ($line in (Get-Content $expFile -Encoding UTF8)) {
        $line = $line.Trim()
        if ($line -eq "" -or $line.StartsWith("#")) { continue }
        $eq = $line.IndexOf("=")
        if ($eq -lt 1) { continue }
        $k = $line.Substring(0, $eq).Trim()
        $v = $line.Substring($eq + 1).Trim()
        if ($k -eq "rc") { $wantRc = $v }
        elseif ($k -eq "must") { [void]$mustList.Add($v) }
        elseif ($k -eq "mustnot") { [void]$mustNotList.Add($v) }
    }

    $etmp = Join-Path $env:TEMP ("impor_e_" + $ebase)
    if (Test-Path $etmp) { Remove-Item $etmp -Recurse -Force -ErrorAction SilentlyContinue }
    New-Item -ItemType Directory -Force -Path $etmp | Out-Null
    $elc = Join-Path $etmp "case.impor"
    Copy-Item $c.FullName $elc -Force
    $eexe = Join-Path $etmp "out.exe"
    $ebo = Join-Path $etmp "bo.txt"
    $ebe = Join-Path $etmp "be.txt"
    $eb = Start-Process -FilePath $Imporc -WorkingDirectory $etmp -NoNewWindow -PassThru `
        -RedirectStandardOutput $ebo -RedirectStandardError $ebe `
        -ArgumentList @("build", ('"' + $elc + '"'), "-o", ('"' + $eexe + '"'))
    if (-not $eb.WaitForExit(240000)) { $eb.Kill(); [void]$bad.Add("$ebase : imporc timeout"); continue }
    $etext = (NormLF ([IO.File]::ReadAllText($ebo))) + (NormLF ([IO.File]::ReadAllText($ebe)))

    $eok = $true
    if ($wantRc -eq "nonzero") {
        if ($eb.ExitCode -eq 0) { $eok = $false; [void]$bad.Add("$ebase : compiled successfully, expected failure") }
    } elseif ($eb.ExitCode -ne [int]$wantRc) {
        $eok = $false; [void]$bad.Add("$ebase : rc=$($eb.ExitCode), expected $wantRc")
    }
    foreach ($m in $mustList) {
        if (-not $etext.Contains($m)) { $eok = $false; [void]$bad.Add("$ebase : diagnostics missing '$m'") }
    }
    foreach ($m in $mustNotList) {
        if ($etext.Contains($m)) { $eok = $false; [void]$bad.Add("$ebase : diagnostics contain forbidden '$m'") }
    }
    if ($eok) { $pass++; Remove-Item $etmp -Recurse -Force -ErrorAction SilentlyContinue }
}

# stage2 is a build artefact; never leave it behind in the repo
if ($UpdateGolden -and $Stage2 -and (Test-Path $Stage2)) {
    Remove-Item $Stage2 -Force -ErrorAction SilentlyContinue
}

$total = $cases.Count + $errCases.Count
Write-Host ""
Write-Host ("pass " + $pass + " / " + $total) -ForegroundColor $(if ($bad.Count -eq 0) { "Green" } else { "Yellow" })
if ($bad.Count -gt 0) {
    Write-Host ("fail " + $bad.Count) -ForegroundColor Red
    foreach ($x in $bad) { Write-Host ("  " + $x) }
    exit 1
}
exit 0