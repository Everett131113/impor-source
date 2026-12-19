# tools/seed_diag_corpus.ps1 —— 生成 conformance\diag\*.json 的种子脚本
#
# 语料是数据，不是代码：跑 diag_conformance.ps1 的人只需要 JSON。
# 但 100+ 条用例里有几条必须"算"出来（300 字的名字、70 层嵌套循环），
# 手写 JSON 容易写错还看不清。所以用这一段脚本生成，生成完就能提交。
#
#   pwsh -File tools\seed_diag_corpus.ps1
#
# 注意：这里只写"输入 + 期望"，不写"实际输出"。期望值是人给的规格；
# 如果实际和期望不一致，先判断是语料写错还是编译器错了，别反过来改期望。

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dir  = Join-Path $root 'conformance\diag'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$utf8 = [Text.UTF8Encoding]::new($false)

function Case([string]$name, [string]$src, [string]$code, [int]$line, [string[]]$must, [int]$count = 1, [string[]]$mustnot = @()) {
    [pscustomobject]@{
        name   = $name
        src    = $src
        expect = [pscustomobject]@{ clean = $false; code = $code; line = $line; count = $count; must = $must; mustnot = $mustnot }
    }
}
function Clean([string]$name, [string]$src) {
    [pscustomobject]@{
        name   = $name
        src    = $src
        expect = [pscustomobject]@{ clean = $true; code = ''; line = 0; count = 0; must = @(); mustnot = @() }
    }
}

$syntax = [System.Collections.ArrayList]::new()

# ---------- E2002：该跟名字的地方没跟名字 / 结构不完整 ----------
[void]$syntax.Add((Case '001_var_no_name'      "var  = 1`n"                           'E2002' 1 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '002_var_at_eof'       "var"                                  'E2002' 1 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '003_class_no_name'    "class`n"                              'E2002' 1 @('class 后面要跟类名')))
[void]$syntax.Add((Case '004_def_no_name'      "def ()`n"                             'E2002' 1 @('def 后面要跟函数名')))
[void]$syntax.Add((Case '005_def_no_paren'     "def f`n"                               'E2004' 1 @("def 后面缺少 '('")))
[void]$syntax.Add((Case '006_interface_no_name' "interface`n"                          'E2002' 1 @('interface 后面要跟名字')))
[void]$syntax.Add((Case '007_exception_no_name' "exception`n"                          'E2002' 1 @('exception 后面要跟名字')))
[void]$syntax.Add((Case '008_abstract_not_class' "abstract def f()`n"                  'E2002' 1 @('abstract 后面要跟 class')))
[void]$syntax.Add((Case '009_enum_no_name'     "enum`n"                                'E2002' 1 @('enum 后面要跟名字')))
[void]$syntax.Add((Case '010_new_no_class'     "var a = new`n"                         'E2002' 1 @('new 后面要跟类名')))
[void]$syntax.Add((Case '011_import_as_no_name' "import a as`n"                        'E2002' 1 @('as 后面要跟名字')))
[void]$syntax.Add((Case '012_import_no_name'   "import`n"                              'E2002' 1 @('import 后面要跟')))
[void]$syntax.Add((Case '013_from_no_module'   "from import x`n"                       'E2002' 1 @('from 后面要跟模块名')))
[void]$syntax.Add((Case '014_for_no_var'       "for in [1]`n"                          'E2002' 1 @('for 后面要跟变量名')))
[void]$syntax.Add((Case '015_for_no_in'        "for x [1]`n"                           'E2002' 1 @('for 语句缺少 in')))
[void]$syntax.Add((Case '016_dict_no_colon'     "var d = {`"a`": 1, `"b`"}`n"             'E2002' 1 @("字典字面量缺少 ':'")))
[void]$syntax.Add((Case '018_dot_no_attr'      "var a = b.`n"                          'E2002' 1 @("'.' 后面要跟属性名")))
[void]$syntax.Add((Case '019_block_not_indented' "if true`nprint(1)`n"                 'E2002' 2 @('语句块要用')))
[void]$syntax.Add((Case '020_with_no_as'       "with open(`"a`")`n    print(1)`n"      'E2002' 1 @('with 后面要跟 as 名字')))

# ---------- E2004：括号没闭合 ----------
[void]$syntax.Add((Case '021_unclosed_paren'   "print(1`n"                             'E2004' 1 @("缺少 ')'")))
[void]$syntax.Add((Case '022_unclosed_bracket' "var a = [1, 2`n"                       'E2004' 1 @("缺少 ']'")))
[void]$syntax.Add((Case '023_unclosed_brace'   "var d = {1: 2`n"                       'E2004' 1 @("缺少 '}'")))
# catch 不写括号是合法写法（`catch` 后面直接换行），所以这里必须带括号才缺
[void]$syntax.Add((Case '024_catch_no_paren'   "try`n    print(1)`ncatch (`n    print(2)`n" 'E2004' 3 @("缺少 ')'")))
# 括号没闭合时不恢复：这段在旧实现里会报 8 条假的「缺少 ')'」，行号从 6 漂到 12
[void]$syntax.Add((Case '025_unclosed_paren_nested' "print(add(1, 2)`nprint(1)`n"       'E2004' 1 @("缺少 ')'") 1 @('第2行: SyntaxError: 缺少')))
# 多行实参里的括号：换行被词法器吞掉，同样只报一条
[void]$syntax.Add((Case '026_multiline_args_unclosed' "print(`n    1,`n    2`n"         'E2004' 1 @("缺少 ')'")))

# ---------- E2003：表达式不完整 ----------
[void]$syntax.Add((Case '027_expr_op_end'      "var a = 1 +`n"                         'E2003' 1 @('表达式不完整')))
[void]$syntax.Add((Case '028_expr_eq_end'      "var c = `n"                            'E2003' 1 @('表达式不完整')))
# `def f():\n    return` 本身是合法的（返回 nil），放进干净用例；这里换成真的缺值
[void]$syntax.Add((Case '029_return_expr_missing' "def f():`n    return +`nprint(f())`n" 'E2003' 2 @('表达式不完整')))
# 上一行是缺陷所在：报在行尾的错要回指上一行，否则会照着正确的行改
[void]$syntax.Add((Case '030_error_points_back' "var a = 1`nvar b =`nvar d = 4`n"      'E2003' 2 @('表达式不完整')))

# ---------- E2009：break/continue 位置 ----------
[void]$syntax.Add((Case '031_break_outside'    "break`n"                               'E2009' 1 @('break 不在循环里')))
[void]$syntax.Add((Case '032_continue_outside' "continue`n"                            'E2009' 1 @('continue 不在循环里')))
# 曾经挂在 def 体里：顶层循环停在孤立 DEDENT 上不前进，编译永不返回
[void]$syntax.Add((Case '033_break_in_def'     "def f():`n    break`n"                 'E2009' 2 @('break 不在循环里')))
[void]$syntax.Add((Case '034_continue_in_if_in_def' "def f():`n    if true:`n        continue`n" 'E2009' 3 @('continue 不在循环里')))

# ---------- E2007 / E2101 / E2102 / E2011：形参与名字 ----------
[void]$syntax.Add((Case '035_default_not_last' "def f(a = 1, b):`n    return a`n"      'E2007' 1 @('带默认值的形参必须放在最后')))
[void]$syntax.Add((Case '036_default_expr'     "var x = 1`ndef f(a = x):`n    return a`n" 'E2007' 2 @('默认值只支持字面量')))
[void]$syntax.Add((Case '037_default_too_many' ("def f(" + ((1..9 | ForEach-Object { "a$_ = $_" }) -join ', ') + "):`n    return 1`n") 'E2007' 1 @('默认值最多 8 个')))
[void]$syntax.Add((Case '038_param_name_invalid' "def f(1):`n    return 1`n"           'E2101' 1 @('参数名不合法')))
# 名字长度的上限只在 import / 模块名这条路径上真的检查（代码里是 256 字节缓冲），
# var 名不设上限。语料必须照实现写，不能照愿望写。
[void]$syntax.Add((Case '039_name_too_long'    ("import " + ('a' * 300) + "`n")          'E2102' 1 @('模块名太长')))
[void]$syntax.Add((Case '040_enum_value_not_int' "enum E {`n    A = `"x`"`n}`n"        'E2011' 2 @('enum 成员的值只支持整数字面量')))

# ---------- E1014：契约（接口没实现完） ----------
[void]$syntax.Add((Case '041_implements_incomplete' "interface I`n    def f()`n    def g()`nclass C implements I`n    def f()`n        return 1`n" 'E1014' 4 @('implements')))
# E1014 的「修复」以前被 256 字节缓冲截断成「补齐这」，这里用完整短语断言
[void]$syntax.Add((Case '042_implements_incomplete_fix_text' "interface I`n    def f()`nclass C implements I`n    return 1`n" 'E1014' 3 @('implements')))

# ---------- 循环嵌套上限 ----------
$deep = ''
for ($i = 0; $i -lt 70; $i++) { $deep += 'while true { ' }
$deep += 'print(1)'
for ($i = 0; $i -lt 70; $i++) { $deep += ' }' }
$deep += "`n"
[void]$syntax.Add((Case '043_loop_nesting_too_deep' $deep 'E2010' 1 @('循环嵌套过深')))

# ---------- 多错共存：一次报多条，且不报连锁假错 ----------
[void]$syntax.Add((Case '044_three_independent_errors' "var  = 2`nvar c = `nprint(add(1, 2)`n" 'E2002' 1 @('var 后面要跟变量名') 3 @()))
[void]$syntax.Add((Case '045_same_line_one_report' "var  = 1`nprint(1)`n"              'E2002' 1 @('var 后面要跟变量名') 1 @('表达式不完整')))
[void]$syntax.Add((Case '046_error_then_next_line_ok' "var  = 1`nvar b = 2`nprint(b)`n" 'E2002' 1 @('var 后面要跟变量名')))

# ---------- 语法错之外的编译期错误 ----------
# `import` 找不到模块是**运行期**报的（编译过、跑起来报 E1015），所以它属于
# runtime 语料，不在这里；这里只留编译期能判的：词法层无法识别的字符。
[void]$syntax.Add((Case '047_unknown_char'     "var a = 1 `$ 2`n"                      'E2099' 1 @('无法识别的字符')))
# 下面的形状是 AI 生成 Impor 时真的会写出来的东西：super 的三种写坏、
# 点号后面断掉、match/enum 的成员表用错括号、把 JS 的写法带进来。
[void]$syntax.Add((Case '048_super_bare'       "class A`n    def f()`n        super`n" 'E2002' 3 @('super 后面要跟 .方法名()')))
[void]$syntax.Add((Case '049_super_dot_only'   "class A`n    def f()`n        super.`n" 'E2002' 3 @('super. 后面要跟方法名')))
[void]$syntax.Add((Case '050_super_no_call'    "class A`n    def f()`n        super.g`n" 'E2002' 3 @("super.方法 后面要跟 '('")))
[void]$syntax.Add((Case '051_dot_no_class'     "var a = .b`n"                           'E2003' 1 @('表达式不完整')))
[void]$syntax.Add((Case '052_match_bad_member' "match 1`n    1`n"                       'E2002' 2 @('match 体里只能写 case / default')))
[void]$syntax.Add((Case '054_keyword_misplaced' "var a = 1`nelse`n"                     'E2002' 2 @() ))
[void]$syntax.Add((Case '056_brace_unclosed_block' "while true { print(1)`n"            'E2004' 1 @("缺少 '}'")))
[void]$syntax.Add((Case '057_call_unclosed_after_arg' "print(f(1)`n"                    'E2004' 1 @("缺少 ')'")))
[void]$syntax.Add((Case '058_index_unclosed'   "var a = [1]`nprint(a[0`n"                'E2004' 2 @("缺少 ']'")))
[void]$syntax.Add((Case '059_two_errors_two_lines' "var  = 1`nvar  = 2`n"                'E2002' 1 @('var 后面要跟变量名') 2 @()))
[void]$syntax.Add((Case '060_error_after_valid_block' "def ok():`n    return 1`nvar  = 2`n" 'E2002' 3 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '061_error_in_nested_block' "if true:`n    var  = 1`n"           'E2002' 2 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '062_error_in_class_body' "class A`n    var  = 1`n"              'E2002' 2 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '063_error_in_while_body' "while true:`n    var  = 1`n"          'E2002' 2 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '064_error_in_for_body' "for x in [1]:`n    var  = 1`n"          'E2002' 2 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '065_error_after_multiline_call' "print(`n    1`n)`nvar  = 1`n"  'E2002' 4 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '066_error_after_string_line' "var s = `"a`nb`"`nvar  = 1`n"     'E2002' 3 @('var 后面要跟变量名')))
[void]$syntax.Add((Case '067_default_literal_bool' "def f(a = true, b):`n    return a`n" 'E2007' 1 @('带默认值的形参必须放在最后')))
[void]$syntax.Add((Case '068_two_defaults_order' "def f(a = 1, b = 2, c):`n    return a`n" 'E2007' 1 @('带默认值的形参必须放在最后')))
[void]$syntax.Add((Case '069_param_name_keyword' "def f(if):`n    return 1`n"            'E2101' 1 @('参数名不合法')))
[void]$syntax.Add((Case '070_module_name_too_long' ("from " + ('m' * 300) + " import x`n") 'E2102' 1 @('模块名太长')))

$syntax | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $dir 'syntax.json') -Encoding utf8NoBOM
"已生成 syntax.json：$($syntax.Count) 条"

# ---------- 干净用例：诊断不许乱报 ----------
$clean = [System.Collections.ArrayList]::new()
[void]$clean.Add((Clean '101_var_and_print'    "var a = 1`nprint(a)`n"))
[void]$clean.Add((Clean '102_arith'            "print(1 + 2 * 3 - 4 / 2)`n"))
[void]$clean.Add((Clean '103_string_ops'       "var s = `"abc`"`nprint(s + `"def`")`n"))
[void]$clean.Add((Clean '104_list'             "var a = [1, 2, 3]`nprint(a[0])`n"))
[void]$clean.Add((Clean '105_dict'             "var d = {`"a`": 1}`nprint(d[`"a`"])`n"))
[void]$clean.Add((Clean '106_def_return'       "def add(a, b):`n    return a + b`nprint(add(1, 2))`n"))
[void]$clean.Add((Clean '107_if_else'          "if true:`n    print(1)`nelse:`n    print(2)`n"))
[void]$clean.Add((Clean '108_while_break'      "var i = 0`nwhile i < 3:`n    i = i + 1`n    break`n"))
[void]$clean.Add((Clean '109_for_loop'         "for x in [1, 2]:`n    print(x)`n"))
[void]$clean.Add((Clean '110_class_extends'    "class A`n    def f()`n        return 1`nclass B(A)`n    def g()`n        return 2`n"))
[void]$clean.Add((Clean '111_comment_only'     "# 只有注释`n"))
[void]$clean.Add((Clean '112_blank_lines'      "`n`nvar a = 1`n`n`nprint(a)`n`n"))
[void]$clean.Add((Clean '113_unicode_name'     "var 中文 = 1`nprint(中文)`n"))
[void]$clean.Add((Clean '114_default_params'   "def f(a, b = 2):`n    return a + b`nprint(f(1))`n"))
[void]$clean.Add((Clean '115_nested_block'     "if true:`n    if true:`n        print(1)`n"))
[void]$clean.Add((Clean '116_trailing_spaces'  "var a = 1   `nprint(a)   `n"))
[void]$clean.Add((Clean '117_crlf'             "var a = 1`r`nprint(a)`r`n"))
[void]$clean.Add((Clean '118_no_trailing_newline' "var a = 1`nprint(a)"))
[void]$clean.Add((Clean '119_deep_but_under_limit' ("var i = 0`nwhile i < 1 { " + ('if true { ' * 10) + 'i = 1' + (' }' * 10) + " }`n")))
[void]$clean.Add((Clean '120_char_strings'     "var s = `"`"`nprint(`"ok`")`n"))
[void]$clean.Add((Clean '121_return_bare'      "def f():`n    return`nprint(f())`n"))
[void]$clean.Add((Clean '122_var_no_init'      "var a`nprint(a)`n"))
[void]$clean.Add((Clean '123_set_literal'      "var d = {1}`nprint(d)`n"))
[void]$clean.Add((Clean '124_try_catch_bare'   "try`n    print(1)`ncatch`n    print(2)`n"))
[void]$clean.Add((Clean '125_match_ok'         "match 1`n    case 1:`n        print(1)`n    default:`n        print(2)`n"))
[void]$clean.Add((Clean '126_enum_ok'          "enum E { A, B = 5 }`nprint(E.A)`n"))
[void]$clean.Add((Clean '127_lambda'           "var f = lambda x: x + 1`nprint(f(1))`n"))
[void]$clean.Add((Clean '128_super_ok'         "class A`n    def f()`n        return 1`nclass B(A)`n    def f()`n        return super.f()`n"))
[void]$clean.Add((Clean '129_brace_style'      "if true { print(1) }`n"))
[void]$clean.Add((Clean '130_semicolons'       "var a = 1; var b = 2; print(a + b)`n"))
[void]$clean.Add((Clean '131_break_in_nested_loop' "for x in [1]:`n    while true:`n        break`n"))
[void]$clean.Add((Clean '132_continue_ok'      "var i = 0`nwhile i < 3:`n    i = i + 1`n    continue`n"))
[void]$clean.Add((Clean '133_multiline_call'   "print(`n    1`n)`n"))
[void]$clean.Add((Clean '134_string_with_brace' "var s = `"{not a block}`"`nprint(s)`n"))
[void]$clean.Add((Clean '135_comment_after_code' "var a = 1  # 行尾注释`nprint(a)  # 又一条`n"))
[void]$clean.Add((Clean '136_block_comment'    "/* 多行`n   注释 */`nvar a = 1`n"))
[void]$clean.Add((Clean '137_enum_indent_block' "enum E`n    A`n"))
[void]$clean.Add((Clean '138_else_single_stmt'   "if true { print(1) }`nelse print(2)`n"))

$clean | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $dir 'clean.json') -Encoding utf8NoBOM
"已生成 clean.json：$($clean.Count) 条"

# ---------- 运行期诊断：编译过、跑起来才报的码 ----------
# 这批用例的价值在于验证"运行期也走同一套码 + 六段式"，不是只验编译期。
# 判定方式：退出码非 0，且输出里出现期望的码和文案。
$runtime = [System.Collections.ArrayList]::new()
function RunCase([string]$name, [string]$src, [string]$code, [string[]]$must) {
    [pscustomobject]@{
        name   = $name
        src    = $src
        expect = [pscustomobject]@{ runtime = $true; code = $code; line = 0; count = 0; must = $must; mustnot = @() }
    }
}
[void]$runtime.Add((RunCase '201_div_zero'      "print(1 / 0)`n"                          'E1001' @('除数是 0')))
[void]$runtime.Add((RunCase '202_index_error'   "var a = [1]`nprint(a[5])`n"               'E1003' @('下标')))
[void]$runtime.Add((RunCase '203_key_error'     "var d = {`"a`": 1}`nprint(d[`"b`"])`n"    'E1004' @()))
[void]$runtime.Add((RunCase '204_name_error'    "print(nosuchname)`n"                     'E1008' @()))
[void]$runtime.Add((RunCase '205_const_assign'  "const c = 1`nc = 2`n"                    'E1009' @('不可修改')))
[void]$runtime.Add((RunCase '206_attr_error'    "var a = 1`nprint(a.b)`n"                  'E1006' @()))
[void]$runtime.Add((RunCase '207_module_missing' "import nosuchmodule`n"                  'E1015' @('找不到模块')))
[void]$runtime.Add((RunCase '208_int_of_string' "print(1 + `"a`")`n"                      'E1002' @()))

$runtime | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $dir 'runtime.json') -Encoding utf8NoBOM
"已生成 runtime.json：$($runtime.Count) 条"


