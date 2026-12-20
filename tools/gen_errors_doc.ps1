# gen_errors_doc.ps1 —— 从二进制里导出错误码表，重建 docs\errors.md
#
# 规则：码表和文案的唯一真源是 imporc_core\src\core\imp_catalog.c（编译进 imp.exe）。
# 本脚本只做「把二进制里的表写成 Markdown」这一件事，绝不自己发明条目。
# 所以 docs\errors.md 不需要手改——手改下次就没了，这是故意的。
#
# 用法：pwsh -File tools\gen_errors_doc.ps1 [-Check]
#   -Check  只比对，不写文件；发现文档与二进制不一致就退出码 1（CI 用）

param([switch]$Check)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$imp  = Join-Path $root 'imporc_core\build\imp.exe'
$doc  = Join-Path $root 'docs\errors.md'

if (-not (Test-Path -LiteralPath $imp)) { throw "找不到 $imp，先跑 imporc_core\build.ps1 -NoTest" }

$raw = & $imp --dump-catalog
if ($LASTEXITCODE) { throw "imp --dump-catalog 失败（退出码 $LASTEXITCODE）" }
$cat = ($raw -join "`n") | ConvertFrom-Json
if (-not $cat.entries) { throw "catalog 为空，拒绝生成空文档" }

# 同一个码可能有多条（一种码对应多种触发文案）：按码归并，保留第一条的 why/fix
$order = [System.Collections.Generic.List[string]]::new()
$byCode = @{}
foreach ($e in $cat.entries) {
    if (-not $byCode.ContainsKey($e.code)) {
        $byCode[$e.code] = [pscustomobject]@{
            code  = $e.code
            exc   = $e.exc
            why   = $e.why
            fix   = $e.fix
            layer = $e.layer
            trig  = [System.Collections.Generic.List[string]]::new()
        }
        $order.Add($e.code)
    }
    if ($e.match) { $byCode[$e.code].trig.Add($e.match) }
}

$layerTitle = @{
    core    = '原生核心（编译期 / 运行期）'
    ast     = '受约束 AST 入口'
    python  = '仅参考实现（原生侧不会报）'
    planned = '已规划、尚未实现'
}

function Md-Esc([string]$s) {
    if (-not $s) { return '—' }
    return ($s -replace '\|', '\|' -replace '\r?\n', ' ')
}

$md = [System.Collections.Generic.List[string]]::new()
$md.Add('# Impor 错误码手册')
$md.Add('')
$md.Add('本文件由 `tools\gen_errors_doc.ps1` 从 `imp --dump-catalog` **自动生成**，请勿手改。')
$md.Add('码表与文案的唯一真源是 `imporc_core\src\core\imp_catalog.c`，它被编译进 `imp.exe`；')
$md.Add('文档、二进制、CI 三处读的是同一张表，因此不可能再出现「文档里有、实现里没有」。')
$md.Add('')
$md.Add('每条错误输出都包含五件事：位置（行）／类别／是什么／为什么／怎么改／错误码／文档锚点。')
$md.Add('')
$md.Add('```')
$md.Add('imp --explain E2004     # 查一条错误码')
$md.Add('imp --diag=text a.impor # 一次列出这个文件的全部错误')
$md.Add('imp --diag=json a.impor # 同样的内容，结构化（给宿主和模型）')
$md.Add('```')
$md.Add('')
$md.Add("共 $($order.Count) 个错误码。")

foreach ($layer in @('core', 'ast', 'python', 'planned')) {
    $codes = @($order | Where-Object { $byCode[$_].layer -eq $layer })
    if (-not $codes.Count) { continue }
    $md.Add('')
    $md.Add("## $($layerTitle[$layer])（$($codes.Count) 个）")
    $md.Add('')
    $md.Add('| 错误码 | 类别 | 为什么 | 怎么改 |')
    $md.Add('|---|---|---|---|')
    foreach ($c in $codes) {
        $e = $byCode[$c]
        $md.Add("| [$c](#$c) | $($e.exc) | $(Md-Esc $e.why) | $(Md-Esc $e.fix) |")
    }
}

$md.Add('')
$md.Add('## 逐码详解')
foreach ($c in $order) {
    $e = $byCode[$c]
    $md.Add('')
    $md.Add("<a id=`"$c`"></a>")
    $md.Add("### $c · $($e.exc)")
    $md.Add('')
    if ($e.trig.Count) {
        $md.Add('触发文案：')
        foreach ($t in $e.trig) { $md.Add("- ``$t``") }
        $md.Add('')
    }
    $md.Add("**为什么**：$($e.why)")
    $md.Add('')
    $md.Add("**怎么改**：$($e.fix)")
}

$text = ($md -join "`n") + "`n"

if ($Check) {
    if (-not (Test-Path -LiteralPath $doc)) { "文档不存在：$doc"; exit 1 }
    $old = Get-Content -LiteralPath $doc -Raw -Encoding UTF8
    # 比对前统一换行：Set-Content 在 Windows 上写 CRLF，而 $text 是 `n 拼的，
    # 不归一化的话这个闸门永远是红的（第一次跑就踩到了）。
    $norm = { param($s) if ($null -eq $s) { '' } else { $s -replace "`r`n", "`n" } }
    if ((& $norm $old) -ne (& $norm $text)) {
        "docs\errors.md 与二进制里的码表不一致（码数 $($order.Count)，内容有差异）。跑 tools\gen_errors_doc.ps1 重建。"
        exit 1
    }
    "docs\errors.md 与 imp --dump-catalog 一致（$($order.Count) 个码）"
    exit 0
}

# 用 WriteAllText 而不是 Set-Content：Set-Content 会按行数组重排并补结尾换行，
# 写回去的字节和 $text 不是同一份，-Check 就会永远对不上。这里逐字节写。
[IO.File]::WriteAllText($doc, $text, [Text.UTF8Encoding]::new($false))
"已重建 docs\errors.md：$($order.Count) 个码，$($cat.entries.Count) 条触发文案"
