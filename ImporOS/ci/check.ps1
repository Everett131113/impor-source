# ImporOS CI 静态检查（不需要编译器/Impor 工具链）
#
# 检查项：
#   1. 版本号在 kernel / libmap / klog 横幅 / README 里一致（1.6.0）
#   2. 命令表条目数 = 67
#   3. 十五个库的 api() 条目数 = 47 / 28 / 30 / 17 / 13 / 43 / 19 / 21 / 11 /
#      19 / 12 / 14 / 17 / 11 / 15（合计 317）
#   4. shell 不许直连 vfs 的读写/列举/建删改（必须走 syscall 包装）
#   5. 自检入口与版本入口存在
#   6. FFI 允许清单 .impor/ffi_allow.json 存在且含七个 DLL
#      （msvcrt/kernel32/ws2_32/winhttp/bcrypt/user32/gdi32）
#   7. 自检项数与自检结果文件一致（243）
#   8. --winhost 窗口宿主入口存在
#
# 用法： pwsh -File ci/check.ps1

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$src = Join-Path $root "src"
$failed = 0

function Check($name, $ok, $detail) {
    if ($ok) {
        Write-Host "  [  OK  ] $name"
    } else {
        Write-Host "  [ FAIL ] $name  $detail"
        $script:failed = $script:failed + 1
    }
}

function Count-Matches($file, $pattern) {
    return (Select-String -Path (Join-Path $src $file) -Pattern $pattern).Count
}

$version = "1.6.0"
Check "kernel 版本号" ((Get-Content -Raw (Join-Path $src "kernel.impor")) -match '"version": "1\.6\.0"')
Check "libmap 版本号" ((Get-Content -Raw (Join-Path $src "libmap.impor")) -match 'return "1\.6\.0"')
Check "横幅 1 . 6" ((Get-Content -Raw (Join-Path $src "klog.impor")) -match 'I M P O R O S   1 \. 6')
Check "README 版本" ((Get-Content -Raw (Join-Path $root "README.md")) -match '# ImporOS 1\.6')

Check "命令表 67 条" ((Count-Matches "shell.impor" '{"cmd": ') -eq 67) $(Count-Matches "shell.impor" '{"cmd": ')
Check "lib.api 47" ((Count-Matches "lib.impor" '^        \["') -eq 47)
Check "textlib.api 28" ((Count-Matches "textlib.impor" '^        \["') -eq 28)
Check "mathlib.api 30" ((Count-Matches "mathlib.impor" '^        \["') -eq 30)
Check "pathlib.api 17" ((Count-Matches "pathlib.impor" '^        \["') -eq 17)
Check "fmtlib.api 13" ((Count-Matches "fmtlib.impor" '^        \["') -eq 13)
Check "win.api 43" ((Count-Matches "win.impor" '^        \["') -eq 43)
Check "net.api 19" ((Count-Matches "net.impor" '^        \["') -eq 19)
Check "user.api 21" ((Count-Matches "user.impor" '^        \["') -eq 21)
Check "crypto.api 11" ((Count-Matches "crypto.impor" '^        \["') -eq 11)
Check "tui.api 19" ((Count-Matches "tui.impor" '^        \["') -eq 19)
Check "drv.api 12" ((Count-Matches "drv.impor" '^        \["') -eq 12)
Check "intr.api 14" ((Count-Matches "intr.impor" '^        \["') -eq 14)
Check "edit.api 17" ((Count-Matches "edit.impor" '^        \["') -eq 17)
Check "gui.api 11" ((Count-Matches "gui.impor" '^        \["') -eq 11)
Check "pkg.api 15" ((Count-Matches "pkg.impor" '^        \["') -eq 15)

$direct = Select-String -Path (Join-Path $src "shell.impor") -Pattern 'vfs\.(read|write|append|list|stat|mkdir|remove|rename)\('
$directDetail = ""
if ($direct) {
    $directDetail = ($direct | ForEach-Object { "第 $($_.LineNumber) 行" }) -join ", "
}
Check "shell 无直连 vfs 读写" ($null -eq $direct) $directDetail

Check "kernel 有 --selftest" ((Get-Content -Raw (Join-Path $src "kernel.impor")) -match '"--selftest"')
Check "kernel 有 --script" ((Get-Content -Raw (Join-Path $src "kernel.impor")) -match '"--script"')
Check "kernel 有 --app" ((Get-Content -Raw (Join-Path $src "kernel.impor")) -match '"--app"')
Check "kernel 有 --winhost" ((Get-Content -Raw (Join-Path $src "kernel.impor")) -match '"--winhost"')

$ffi = Join-Path $src ".impor\ffi_allow.json"
Check "ffi_allow.json 存在" (Test-Path $ffi)
if (Test-Path $ffi) {
    $raw = Get-Content -Raw $ffi
    Check "允许清单含七个 DLL" ($raw -match "msvcrt" -and $raw -match "kernel32" -and $raw -match "ws2_32" -and $raw -match "winhttp" -and $raw -match "bcrypt" -and $raw -match "user32" -and $raw -match "gdi32")
}

$selftest = Join-Path $root "自检结果.txt"
if (Test-Path $selftest) {
    $sel = Get-Content -Raw $selftest
    Check "自检结果 243 项全过" ($sel -match "通过 243 项，失败 0 项")
}

Write-Host ""
if ($failed -eq 0) {
    Write-Host "  静态检查全过（版本 $version）"
    exit 0
}
Write-Host "  静态检查失败 $failed 项"
exit 1
