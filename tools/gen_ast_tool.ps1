param(
    [string]$SchemaPath = 'ai\impor-ast.schema.json',
    [string]$OutPath    = 'ai\impor-ast.tool.json'
)
# gen_ast_tool.ps1 —— 由 schema 生成 OpenAI 风格 function calling 工具定义
#
# 为什么要生成而不是手写：两份文件描述同一件事，手写必然漂移。
# 这份脚本让 ai/impor-ast.schema.json 成为唯一真源，工具定义只是它的包装。
# 只用 PowerShell，不需要 Python —— 与"干净机器重建"的口径一致。
#
# 踩过的坑（写在这里省下一次）：
#   * 参数名不能叫 $Schema 又想在脚本里放解析后的对象 —— [string] 类型会把它
#     悄悄强制转成字符串，于是 $schema.PSObject.Properties 只剩 Length。
#   * 别用 [ordered]@{} 装 parameters：ConvertTo-Json 会序列化它的 Length 之类属性。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not [IO.Path]::IsPathRooted($SchemaPath)) { $SchemaPath = Join-Path $root $SchemaPath }
if (-not [IO.Path]::IsPathRooted($OutPath))    { $OutPath = Join-Path $root $OutPath }

$schemaText = Get-Content -LiteralPath $SchemaPath -Raw -Encoding utf8
$schemaObj = $schemaText | ConvertFrom-Json

$params = @{}
foreach ($p in $schemaObj.PSObject.Properties) {
    if ($p.Name -eq '$schema' -or $p.Name -eq '$id' -or $p.Name -eq 'title') { continue }
    $params[$p.Name] = $p.Value
}

$tool = @{
    type = 'function'
    function = @{
        name = 'impor_ast'
        description = '提交一段受约束的 Impor AST（节点树），由宿主校验后直接执行；不生成源码文本。字段是封闭集合：未知节点 E2202，未知字段 E2208，超限 E2206。'
        parameters = $params
    }
}

$json = $tool | ConvertTo-Json -Depth 100
[IO.File]::WriteAllText($OutPath, $json, (New-Object Text.UTF8Encoding($false)))

# 自检：生成物必须是合法 JSON，且节点枚举条数对得上 schema
$back = Get-Content -LiteralPath $OutPath -Raw -Encoding utf8 | ConvertFrom-Json
$stmtKinds = $back.function.parameters.definitions.stmt.oneOf | ForEach-Object { $_.properties.k.const } | Sort-Object -Unique
$exprKinds = $back.function.parameters.definitions.expr.oneOf | ForEach-Object { $_.properties.k.const } | Sort-Object -Unique
if ($stmtKinds.Count -lt 10 -or $exprKinds.Count -lt 15) {
    throw "生成物自检失败：语句 $($stmtKinds.Count) 种 / 表达式 $($exprKinds.Count) 种，schema 没被正确内联"
}
Write-Host ("已生成 {0}（{1:N0} 字节）" -f $OutPath, (Get-Item -LiteralPath $OutPath).Length)
Write-Host ("  语句 {0} 种：{1}" -f $stmtKinds.Count, ($stmtKinds -join ' '))
Write-Host ("  表达式 {0} 种：{1}" -f $exprKinds.Count, ($exprKinds -join ' '))
