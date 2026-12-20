# build_embed.ps1 —— 把核心 + 进程内嵌入层打成 imp_embed.dll
#
# 为什么单独一个脚本而不是塞进 build.ps1：
#   build.ps1 的 -Lib 出的是静态库 impcore.a，给 C 宿主用；宿主若是 Python/Java/Go，
#   需要的是**动态库 + 稳定 C ABI**。两者链接参数不同（-shared、导出符号），
#   混在一个脚本里会让「默认构建」多一个几百 KB 的副产物，干扰每次闸门的产物核对。
#
# 用法：
#   pwsh -File build_embed.ps1            # 用 build\obj 里现成的 .o，重新链 DLL
#   pwsh -File build_embed.ps1 -Rebuild   # 先编译 embed 目标文件再链
#
# 产物：build\imp_embed.dll（x64），导出 imp_embed_inproc.h 里的全部 impor_inproc_* 符号。

param([switch]$Rebuild)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root

$tcc = Join-Path $root '..\impor\tcc\win32\x86_64-win32-tcc.exe'
if (-not (Test-Path -LiteralPath $tcc)) { throw "找不到 x64 tcc：$tcc" }

$objDir = 'build/obj'
if (-not (Test-Path -LiteralPath $objDir)) {
    throw "缺少 $objDir：先跑 .\build.ps1 -NoTest 生成核心目标文件"
}

$embedObj = 'build/obj/imp_embed_inproc.o'
if ($Rebuild -or -not (Test-Path -LiteralPath $embedObj) -or
    ((Get-Item -LiteralPath $embedObj).LastWriteTime -lt (Get-Item -LiteralPath 'src/embed/imp_embed_inproc.c').LastWriteTime)) {
    & $tcc -c -I src/ucd -I src/core 'src/embed/imp_embed_inproc.c' -o $embedObj
    if ($LASTEXITCODE) { throw '编译 imp_embed_inproc.c 失败' }
}

# 核心 .o 里排除 cli 的 main（imp.o），否则 DLL 里有个没人调的 main，
# 还会和宿主进程的入口符号打架。
$objs = @(Get-ChildItem -LiteralPath $objDir -Filter '*.o' |
          Where-Object { $_.BaseName -ne 'imp' } |
          ForEach-Object { 'build/obj/' + $_.Name })

$dll = 'build/imp_embed.dll'
& $tcc -shared -I src/ucd -I src/core @objs -o $dll '-Wl,-stack,67108864' '-Wl,--export-all-symbols'
if ($LASTEXITCODE) { throw "链接 $dll 失败" }

$len = (Get-Item -LiteralPath $dll).Length
Write-Host ("已生成 {0}（{1:N0} 字节）" -f $dll, $len) -ForegroundColor Green

# 导出符号自检：没有导出就等于没用
$bytes = [IO.File]::ReadAllBytes((Resolve-Path $dll))
$txt = [Text.Encoding]::ASCII.GetString($bytes)
foreach ($sym in @('impor_inproc_new', 'impor_inproc_load_src', 'impor_inproc_call', 'impor_inproc_error',
                   'impor_inproc_set_budget_ms', 'impor_inproc_set_host_fn',
                   'impor_inproc_diag_json', 'impor_inproc_diag_text',
                   'impor_inproc_error_code', 'impor_inproc_error_json')) {
    if (-not $txt.Contains($sym)) { throw "DLL 里没有 $sym —— 导出失败" }
}
Write-Host '导出符号自检通过（10 个关键符号都在）' -ForegroundColor Green