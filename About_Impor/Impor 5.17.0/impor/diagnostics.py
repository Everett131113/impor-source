# -*- coding: utf-8 -*-
"""诊断渲染：哪里、是什么、为什么、怎么改，四段一起给，带彩色和上下文片段。

这是语言宪法第 3 条落地的样子：不甩内部代号，直接说清位置和改法。
彩色会自动认终端，IMPOR_COLOR / NO_COLOR 能强行开关。

对外三个口子：
    render_diagnostic(...)  四段式诊断，CLI / REPL / LSP / 编辑器共用
    explain(subject, msg)   给 (为什么, 修复建议)，没命中规则就落到通用兜底
    render_error(...)       旧接口，保持兼容
"""

import os
import re
import sys

from . import lang, messages

# ---------------- 语言 ----------------
def _en():
    return lang.is_en()


def kind_label(kind):
    """Human label for a diagnostic kind in the active language."""
    if not _en():
        return str(kind)
    return KIND_EN.get(str(kind), str(kind))


def _label(zh, en):
    return en if _en() else zh

# ---------------- 颜色 ----------------
_RESET = "\x1b[0m"


def _ansi(code):
    return "\x1b[%sm" % code


_C_KIND = "1;31"      # 错误类别：加粗红
_C_POS = "36"         # 位置：青
_C_CARET = "31"       # 波浪线：红
_C_GUTTER = "2"       # 行号槽：暗
_C_WHY = "1;33"       # 为什么：加粗黄
_C_FIX = "1;32"       # 修复：加粗绿
_C_DIM = "2"


def _enable_windows_ansi():
    """Windows 控制台启用 VT 序列（否则 ANSI 会原样显示）。"""
    if os.name != "nt":
        return
    try:
        import ctypes
        kernel32 = ctypes.windll.kernel32
        handle = kernel32.GetStdHandle(-12)  # STDERR
        mode = ctypes.c_uint32()
        if kernel32.GetConsoleMode(handle, ctypes.byref(mode)):
            kernel32.SetConsoleMode(handle, mode.value | 0x0004)
    except Exception:
        pass


def color_enabled(mode=None, stream=None):
    """判断是否输出彩色。

    mode: None=按环境自动；"always"/"never" 强制。
    优先级：显式 mode > IMPOR_COLOR > NO_COLOR > TERM=dumb > stream.isatty()
    """
    if mode is None:
        mode = os.environ.get("IMPOR_COLOR")
    if mode:
        m = str(mode).strip().lower()
        if m in ("always", "1", "true", "yes", "on"):
            _enable_windows_ansi()
            return True
        if m in ("never", "0", "false", "no", "off"):
            return False
    if os.environ.get("NO_COLOR"):
        return False
    if (os.environ.get("TERM") or "").lower() == "dumb":
        return False
    try:
        stream = stream if stream is not None else sys.stderr
        ok = bool(stream.isatty())
        if ok:
            _enable_windows_ansi()
        return ok
    except Exception:
        return False


def _paint(text, code, on):
    return _ansi(code) + text + _RESET if on else text


# ---------------- 位置解析 ----------------
_POS_RE = re.compile(r"第(\d+)行(?: 列(\d+))?:\s*(.*)", re.S)
_POS_RE_EN = re.compile(r"line\s+(\d+)(?:,\s*col\s+(\d+))?:\s*(.*)", re.S)


def parse_position(message):
    """从 parser 抛出的语法错误消息里拆出 (行号, 列号, 剩下的消息)。

    消息长这样：第3行 列7: 期望 ID，得到 '='   或者   line 3, col 7: expected ID, got '='
    拆不出来就原样返回 (None, None, message)。
    """
    raw = (message or "").strip()
    m = _POS_RE.match(raw) or _POS_RE_EN.match(raw)
    if m:
        return int(m.group(1)), (int(m.group(2)) if m.group(2) else 0), m.group(3).strip()
    return None, None, message


# ---------------- 知识库：为什么 / 修复 ----------------
_GENERIC_WHY = "Impor 执行到这一步时遇到了未预期的情况。"
_GENERIC_FIX = "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。"

# 错误码跨后端统一：解释器、C 后端、imporc 报的是同一个号
ERROR_CODES = {
    "ZeroDivisionError": "E1001",
    "TypeError": "E1002",
    "IndexError": "E1003",
    "KeyError": "E1004",
    "ValueError": "E1005",
    "AttributeError": "E1006",
    "AssertionError": "E1007",
    "NameError": "E1008",
    "ConstError": "E1009",
    "ImportError": "E1010",
    "ModuleNotFound": "E1015",
    "RecursionError": "E1011",
    "RecursionDeep": "E1011",
    "OverflowError": "E1012",
    "MemoryError": "E1013",
    "ContractError": "E1014",
    # 资源闸门这几条都是"预算用完了"，跟语法和类型无关
    "StepLimit": "E1020",
    "TimeLimit": "E1021",
    "MemoryLimit": "E1022",
    "OutputLimit": "E1023",
    "AllocLimit": "E1024",
    "RuntimeError": "E1099",
}

# 语法/编译期错误码，编号跟运行错误分开，永不复用。
# 这类错在开跑之前就被挡住，所以不需要异常名也能附码。
SYNTAX_CODES = {
    "E2001": "未实现的关键字",
    "E2002": "无法解析的记号 / 期望其他记号",
    "E2003": "表达式缺失",
    "E2004": "括号、引号或代码块未闭合",
    "E2005": "缩进层级不一致",
    "E2006": "赋值左侧不可写",
    "E2007": "默认参数 / 变参写法不支持",
    "E2099": "其他语法错误",
}

_SYNTAX_CODE_RULES = [
    (r"已删除的历史写法", "E2002"),
    (r"默认参数|变参|可变参数|缺省参数", "E2007"),
    (r"尚未实现|当前版本不支持|v3\.x 计划|需要块写法", "E2001"),
    (r"表达式缺失|缺少表达式|需要一个值或表达式", "E2003"),
    (r"未闭合|unclosed|缺少闭合|括号.*闭合|缺少 ?}", "E2004"),
    (r"缩进|indent", "E2005"),
    (r"左值|lvalue|赋值左侧", "E2006"),
    (r"无法解析的记号", "E2002"),
    (r"期望 .*得到|期望 ?[A-Z_]+|期望 ID|期望 (数字|字符串|标识符)", "E2002"),
]

# impor explain 用的标题和最小示例：错误码 → 人话
ERROR_TITLES = {
    "E1001": ("ZeroDivisionError", "除数为 0", "var x = 10 / 0"),
    "E1002": ("TypeError", "类型不匹配", 'var x = 1 + "a"'),
    "E1003": ("IndexError", "下标越界", "var a = [1, 2]\nprint(a[5])"),
    "E1004": ("KeyError", "字典键不存在", 'var d = {"a": 1}\nprint(d["b"])'),
    "E1005": ("ValueError", "值不合法", 'print(num("abc"))'),
    "E1006": ("AttributeError", "属性/方法不存在", "var x = 1\nprint(x.nope)"),
    "E1007": ("AssertionError", "断言失败", "expect(1, 2, \"one\")"),
    "E1008": ("NameError", "名字未定义", "print(nope)"),
    "E1009": ("ConstError", "修改了 const", "const A = 1\nA = 2"),
    "E1010": ("ImportError", "模块/名字导入失败", "import no_such_mod"),
    "E1011": ("RecursionError", "递归过深", "def f()\n    return f()\nf()"),
    "E1012": ("OverflowError", "整数溢出", "var x = 9223372036854775807 + 1"),
    "E1013": ("MemoryError", "内存不足", "var a = list(1000000000)"),
    "E1014": ("ContractError", "接口契约不满足", "interface S { def area() { return 0 } }\nclass A implements S { }"),
    "E1015": ("ModuleNotFound", "模块文件不存在", "import no_such_mod"),
    "E1020": ("StepLimit", "执行步数超过上限（疑似死循环）", "var i = 0\nwhile true\n    set i = i + 1"),
    "E1021": ("TimeLimit", "运行时间超过上限（卡住）", "while true\n    sleep(1)"),
    "E1022": ("MemoryLimit", "进程内存超过上限", "var keep = list()\nwhile true\n    arrappend(keep, arrfill(400000, 0))"),
    "E1023": ("OutputLimit", "输出量超过上限（刷屏）", "while true\n    print(1)"),
    "E1024": ("AllocLimit", "单次分配超过上限", "var a = arrfill(50000000, 0)"),
    "E1099": ("RuntimeError", "未分类运行错误", "print(1)"),
}

# English face of the same knowledge base (default). Titles stay short: they
# are printed as `E1008  NameError (undefined name)`.
SYNTAX_CODES_EN = {
    "E2001": "keyword not implemented",
    "E2002": "unparseable token / unexpected token",
    "E2003": "missing expression",
    "E2004": "unclosed bracket, quote or block",
    "E2005": "inconsistent indentation",
    "E2006": "assignment target is not writable",
    "E2007": "default / variadic parameter form not supported",
    "E2099": "other syntax error",
}

ERROR_TITLES_EN = {
    "E1001": "division by zero",
    "E1002": "type mismatch",
    "E1003": "index out of range",
    "E1004": "missing dictionary key",
    "E1005": "invalid value",
    "E1006": "attribute or method does not exist",
    "E1007": "assertion failed",
    "E1008": "undefined name",
    "E1009": "assignment to a const",
    "E1010": "module or name import failed",
    "E1011": "recursion too deep",
    "E1012": "integer overflow",
    "E1013": "out of memory",
    "E1014": "interface contract not satisfied",
    "E1015": "module file does not exist",
    "E1020": "step budget exhausted (possible infinite loop)",
    "E1021": "time budget exhausted (stalled)",
    "E1022": "process memory budget exhausted",
    "E1023": "output budget exhausted",
    "E1024": "single allocation exceeds the budget",
    "E1099": "unclassified runtime error",
}

KIND_EN = {
    "语法错误": "Syntax error",
    "运行错误": "Runtime error",
    "类型错误": "Type error",
    "C 编译错误": "C compile error",
    "测试失败": "Test failed",
    "测试失败·语法错误": "Test failed · syntax error",
    "警告": "Warning",
    "错误": "Error",
}

_RUNTIME_KINDS = {"运行错误", "测试失败", "测试失败·语法错误"}
_RUNTIME_KINDS_EN = {"Runtime error", "Test failed", "Test failed · syntax error"}


def code_info(name_or_code):
    """错误码或异常名 → dict(code,name,title,example,why,fix)；未知返回 None。"""
    key = str(name_or_code or "").strip()
    en = _en()
    if key.upper().startswith("E") and key.upper() in SYNTAX_CODES:
        code = key.upper()
        title = SYNTAX_CODES_EN[code] if en else SYNTAX_CODES[code]
        why = ("Syntax is rejected at compile time; Impor never silently ignores an unsupported form."
               if en else "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。")
        fix = ("Rewrite it as the message suggests; the full list is in docs/errors.md#%s." % code
               if en else "按提示改写为已支持的写法；完整清单见 docs/errors.md#%s。" % code)
        return {"code": code, "name": "SyntaxError", "title": title,
                "example": "", "why": why, "fix": fix}
    if key.upper().startswith("E") and key.upper() in ERROR_TITLES:
        code = key.upper()
        name, title, example = ERROR_TITLES[code]
        if en:
            title = ERROR_TITLES_EN.get(code, title)
    else:
        name = key
        code = ERROR_CODES.get(name)
        if not code:
            return None
        title, example = ERROR_TITLES.get(code, (name, ""))[1:]
        if en:
            title = ERROR_TITLES_EN.get(code, title)
    why, fix = explain(name, "")
    return {"code": code, "name": name, "title": title,
            "example": example, "why": why, "fix": fix}


def format_code_info(info):
    if _en():
        lines = ["%s  %s (%s)" % (info["code"], info["name"], info["title"]),
                 "  Why: " + info["why"],
                 "  Fix: " + info["fix"]]
        if info.get("example"):
            lines.append("  Example:")
            for src in info["example"].split("\n"):
                lines.append("    " + src)
        return "\n".join(lines)
    lines = ["%s  %s（%s）" % (info["code"], info["name"], info["title"]),
             "  为什么：" + info["why"],
             "  修复：" + info["fix"]]
    if info.get("example"):
        lines.append("  示例：")
        for src in info["example"].split("\n"):
            lines.append("    " + src)
    return "\n".join(lines)



def error_code(name):
    """异常名 → 统一错误码；未知统一为 E1099。"""
    return ERROR_CODES.get(str(name or ""), "E1099")


def syntax_code(message):
    """语法错误消息 → 稳定错误码（E2xxx）；无法分类时为 E2099。"""
    for pat, code in _SYNTAX_CODE_RULES:
        if re.search(pat, message or "", re.I):
            return code
    return "E2099"


# (正则, 为什么, 修复)；按顺序匹配第一条命中的规则
_RULES = [
    (r"类型不可比较|不可比较：",
     "Impor 只定义了数字之间、字符串之间的比较。bool 是独立类型，不是数字，"
     "所以 bool 与 bool、bool 与数字都排不出先后；比大小没有答案，就不许编一个出来。",
     "要分真假先后，先 int(x) 显式转换；要比不同类型，先统一类型（str(a) < str(b)）。"),
    (r"算术运算不接受 bool 操作数",
     "bool 不是 0/1 的别名。Impor 不把 true 悄悄算成 1，否则 true + 1 得到 2 这种结果"
     "会一路传进业务数据，而且没人看得出是哪一步变味的。",
     "要数值就写 int(true)（明写的转换，看得见）；要判断就用 and / or / not。"),
    (r"StepLimit|步数达到上限|执行步数",
     "稳定模式按「语句条数」给预算，`while true` / 条件永不收敛的循环会先耗尽预算。"
     "这一层不判断程序对不对，只保证「有限预算内必停」，不会把终端永久占住。",
     "先检查循环条件是否真的会变（`set i = i + 1` 是否在会执行到的分支里）；"
     "长任务确实需要更多步数时显式放宽 `--max-steps`，并自担风险。"),
    (r"TimeLimit|运行时间 .* 超过上限",
     "墙钟闸门按真实时间计。脚本可能卡在等待（输入/网络/原生调用），"
     "也可能只是单步很慢；预算耗尽即熔断，不再无限等。",
     "确认是否在等外部资源；需要长时间运行的任务用 `--max-seconds` 放宽，"
     "或把长任务拆成多段执行。"),
    (r"MemoryLimit|进程内存 .* 达到上限|内存上限",
     "内存闸门采样进程工作集（RSS）。容器在不断累积（数组只增不减、缓存不清理）时，"
     "增长到上限附近就会被拒绝，而不是等操作系统直接杀进程。",
     "检查循环里是否每次都在新建容器而没有释放；把中间结果及时清空，"
     "或显式放宽 `--max-memory`（单位 MB）。"),
    (r"OutputLimit|输出已写",
     "输出闸门统计所有 `print` 落点。刷屏会把终端/日志/管道拖死，"
     "所以输出量本身也要有预算。",
     "删掉循环里的调试打印；确实要大量输出时写文件而不是刷终端，"
     "或用 `--max-output` 显式放宽（单位 KB）。"),
    (r"AllocLimit|单次分配",
     "分配闸门在真正分配之前检查元素数（O(1) 先算长度）。"
     "一次要一个巨型容器时，检查本身不会先把内存吃掉。",
     "分批处理（一次几万元素，处理完就释放），或改用迭代/流式写法；"
     "确需大容器时放宽 `--max-alloc`。"),
    (r"`print` 无括号|print 无括号",
     "print 是内建函数，不是语句关键字；无括号写法在 v4.0.0 已删除。继续放行会被拆成两条无副作用表达式，表现为 rc=0、零输出。",
     "改成唯一写法 print(表达式[, 表达式...])；例如 print(\"hello\") 或 print(x)。"),
    (r"asm 汇编块",
     "asm 是 v5.16.0 的汇编层，只由 native64 后端（n64c）实现；解释器和 C 后端不产出机器码，"
     "所以不会把它翻译成 C。",
     "换后端编译：n64c 源.impor 产物.exe；需要解释器调试时，先把 asm 块换成等价的普通 Impor 语句。"),
    (r"已删除的历史写法",
     "这个写法属于 v3.x 的兼容层，v4.0.0 已在词法/语法层物理删除，不再降级为其他 AST。",
     "按错误里的提示改成唯一写法：func → def、let/local → var、loop → while true、then → 冒号或大括号块、unless → if not、裸 print → print(...)。"),
    (r"尚未实现（v3\.x|当前版本不支持|不再静默接受",
     "这个保留字/语法还没有在当前发布线实现。Impor 选择明确拒绝，而不是静默忽略后继续执行。",
     "删除该写法，改用已实现的等价写法；不要依赖它当前会产生任何效果。"),
    (r"无法解析的记号",
     "这个记号不允许出现在语句的这个位置，解析器无法把它接进当前语法结构。",
     "检查前一行是否已经写完整（是否漏了逗号、括号或运算符），必要时先把这一行注释掉再定位。"),
    (r"期望 .*得到|期望 ?[A-Z_]+|期望 ID|期望 (数字|字符串|标识符)",
     "语法在这一处要求出现指定的成分，但当前记号不是它。",
     "按提示把该处替换成要求的成分；常见原因是漏写逗号、括号未闭合或关键字拼错。"),
    (r"表达式缺失|需要一个值或表达式|缺少表达式",
     "该位置需要一个值或表达式，但语句在这里提前结束了。",
     "在 =、return、(、[ 之后补上变量、字面量或表达式；也可以先只声明变量，再单独赋值。"),
    (r"头部标记|FormatError|HEADER_MARK|头部",
     "文件缺少 Impor 的头部标记行（v2.3 起已可选，但显式格式检查仍会报）。",
     '在首行补上 important<<DAY<<english("English"):；如果只是想让脚本跑起来，可直接用 impor run。'),
    (r"未闭合|unclosed|缺少闭合|括号.*闭合|缺少 ?}",
     "括号、引号或代码块没有闭合，解析器读到文件末尾仍在等待结尾。",
     "补上缺少的 }、) 或结束引号；编辑器里可用括号匹配快速定位未闭合的位置。"),
    (r"缩进|indent",
     "同一代码块的缩进层级不一致（常见于空格与 Tab 混用）。",
     "同一代码块统一用 4 个空格缩进，并让同级语句左对齐。"),
    (r"未定义|NameError|未定义变量|找不到名字",
     "Impor 不做隐式全局：名字必须先用 var / const / def / import 声明，之后才能使用。",
     "先用 var x = ... 声明，或用 import 引入；同时检查拼写与大小写是否一致。"),
    (r"函数需要 .* 个参数|参数个数|CallError.*参数",
     "调用时传入的实参个数与函数定义不一致。",
     "按函数定义补齐或删减实参；确实需要可选参数时，在函数里给形参一个默认值。"),
    (r"不是可调用对象|不可调用",
     "这个表达式的结果不是函数或类，不能加括号调用。",
     "检查是否被同名变量覆盖（例如用内建名当变量名），或确认函数已经定义、导入成功。"),
    (r"OverflowError|整数溢出|E1012",
     "交付层把整数固定为 int64（−9223372036854775808 ~ 9223372036854775807）。"
     "加减乘越界时报错中止，而不是像 C 那样静默回绕成一个错误的值。",
     "缩小数值范围，或把大数拆成多步并检查边界；确实需要任意精度时用 "
     "`impor run 脚本.impor --big`（C 产物按 int64 编译，不提供大整数）。"),
    (r"ZeroDivisionError|除以 0|除数为 0|division by zero",
     "除数是 0，数学上没有定义，运行无法继续。",
     "在除法前判断除数（if b != 0 { ... }），或先检查数据来源是否可能为 0。"),
    (r"IndexError|下标|越界|索引",
     "下标超出了容器的有效范围（Impor 下标从 0 开始，-1 表示最后一项）。",
     "先用 len(容器) 检查边界，或改用 for x in 容器 / range(len(容器)) 遍历。"),
    (r"ContractError|实现 .* 缺少方法|接口 .* 未定义",
     "类声明了 implements，但接口要求的方法在类（含基类）里找不到。",
     "补齐接口里列出的方法，或从 implements 列表里移除该接口；只声明不实现现在会直接报错。"),
    (r"TypeError|类型不匹配|不能将|不支持 .*类型",
     "操作数的类型不匹配；Impor 不做隐式类型转换。",
     "用 str() / num() / int() / float() 显式转换后再运算，或修正其中一个操作数。"),
    (r"ConstError|常量 .* 不可修改|只读",
     "const 声明的名字是只读的，再次赋值会破坏它的不变式。",
     "确实需要修改就把它声明成 var；否则把赋值改成对另一个变量的计算。"),
    (r"AssertionError|断言失败",
     "assert 后面的条件求值为 false，说明代码假设不成立。",
     "检查断言的前置条件，必要时在断言前打印相关变量，确认哪一步和预期不一致。"),
    (r"递归|RecursionDeep|栈溢出",
     "递归层数超过了上限，继续下去会耗尽调用栈。",
     "检查递归的终止条件是否会到达；也可以把递归改写成循环。"),
    (r"FFIArchError",
     "解释器与目标库的位数不一致：64 位 Python 装不进 32 位 DLL，反之亦然。",
     "用 impor build 产出的 32 位 exe 调用 32 位库，或用 --c-source 以 cl / gcc -m64 编 64 位库；不要把它当成签名问题。"),
    (r"FFIAccessError",
     "原生库不在 FFI 允许清单里；允许清单在编译期烘焙，运行时不能临时扩展。",
     "在 .impor/ffi_allow.json 的 allow 数组登记库文件名（或设置 IMPOR_FFI_ALLOW，分号/逗号都可），然后重新 build。"),
    (r"FFIError",
     "原生库或函数不可用，或 FFI 参数/返回类型与函数签名不匹配。",
     "确认库文件存在、函数名拼写正确，并让 argtypes 与原生函数签名逐项一致；C 后端只支持字面量 argtypes。"),
    (r"AccessError|private 符号|不能跨文件",
     "模块顶层的 private 符号只在定义它的文件内可见，跨文件访问会被拒绝。",
     "把该符号改成 public（去掉 private），或在模块里提供一个公开函数转发；确实要跨文件共享就显式导出。"),
    (r"ValueError|值不合法|JSON 解析失败|正则无效|字节值必须", 
     "传入了无法转换成目标类型的值，或内容不符合该函数的取值范围。",
     "检查输入是否为合法数字 / JSON / 正则；转换前先判断空串和非法字符，不要直接假定输入可信。"),
    (r"ImportError|ModuleNotFound|模块 .* 未找到|导入.*失败",
     "导入的名字在模块搜索路径里找不到对应的文件或包。",
     "确认文件名（含 .impor 后缀）与相对路径正确；可用 impor list-modules 查看当前可发现的模块。"),
    (r"AttributeError|无属性|没有属性",
     "这个对象 / 类 / 实例上没有该属性。",
     "检查属性名拼写；实例属性要在 __init__ 里先赋值，再去读取。"),
    (r"ScopeError|super\(\)|nonlocal",
     "这个名字或调用在当前作用域里不可用。",
     "把代码放到允许的作用域里（例如 super() 只能写在类方法中），或改用显式传参。"),
    (r"OpError|未知运算符|未知单目",
     "这个运算符不适用于当前的操作数，或运算符本身写错了。",
     "检查运算符拼写与两侧类型；逻辑运算请用 and / or / not。"),
    (r"lvalue|左值|赋值左侧",
     "赋值左侧必须是可写目标：变量、下标或属性。",
     "把左侧改成已声明的变量，或检查下标 / 属性表达式是否写错。"),
    (r"C 编译错误|tcc|C 后端",
     "C 后端没能接受生成的 C 代码，通常是某个 Impor 语法还没有对应的 C 生成规则。",
     "先用 impor run 得到解释器级诊断；确认没有超出 C 后端支持的语法子集。"),
    # Quick Fix 扩面：常见的解析、类型、访问错误都补上
    (r"缺少 return|没有返回|must return|返回值缺失",
     "函数声明了返回类型或调用方需要结果，但执行路径没有 return，得到的是 null。",
     "在函数末尾补 return 表达式；有分支的函数要保证每条分支都返回，或在末尾给默认返回值。"),
    (r"不穷尽|non-exhaustive|match .* 缺少|未覆盖.*分支|缺少分支",
     "match 没有覆盖 ADT/枚举的所有构造子，运行时可能落到没有分支处理的值。",
     "补齐缺少的分支；暂时无法处理时显式写 else / _ 分支，并在分支里 raise 或返回安全值。"),
    (r"重复定义|already defined|重复声明|重名",
     "同一作用域里同名符号被声明了两次，后一个会覆盖前一个，通常不是本意。",
     "改掉其中一个名字；确实需要覆盖时先删除旧声明，或把第二个放进独立作用域。"),
    (r"类型不匹配|期望类型|期望 .* 得到 .*|type mismatch",
     "静态检查发现表达式类型与声明/参数/返回值要求的类型不一致，Impor 不做隐式转换。",
     "按提示改成目标类型（num/str/bool/list/dict），或修正变量声明与函数签名。"),
    (r"await|异步函数|async",
     "async 函数返回的是任务对象，不 await 就直接使用会拿到任务而不是结果。",
     "在调用前加 await，或把调用放进 run_tasks / 事件循环；同步上下文里不要直接 await。"),
    (r"载荷|ADT|构造子|variant|字段数量",
     "ADT 构造子的载荷字段与声明不一致（数量、顺序或类型不对）。",
     "按 ADT 声明补齐载荷；用 match 解构时字段顺序要与声明一致。"),
    (r"FFI|外部函数|native|签名",
     "FFI 调用的参数或返回类型与原生函数签名不匹配，或该后端不支持 FFI。",
     "对照原生函数签名检查参数个数与类型；C 后端/自举目前只保证解释器侧的 FFI。"),
]


_RULES_EN = [
    (r"类型不可比较|不可比较：|not comparable",
     "Impor defines ordering only between numbers and between strings. bool is a type of its own, not a number, "
     "so bool vs bool and bool vs number have no ordering at all. No answer exists, so none is invented.",
     "Convert explicitly first: int(a) < int(b) to order truth values, or str(a) < str(b) for mixed types."),
    (r"算术运算不接受 bool 操作数|does not accept bool operands",
     "bool is not an alias for 0/1. Impor refuses to turn true into 1 behind your back, because `true + 1` "
     "silently becoming 2 travels into real data and nobody can point at the step where it went wrong.",
     "Write int(true) when you mean the number; use and / or / not when you mean logic."),
    (r"StepLimit|步数达到上限|执行步数",
     "Stable mode budgets statements, so `while true` or any loop whose condition never converges runs out of budget. "
     "This layer does not judge correctness; it guarantees a finite run instead of hanging the terminal.",
     "Check that the loop condition can actually change (`set i = i + 1` inside a reachable branch). "
     "For genuinely long jobs, raise `--max-steps` explicitly."),
    (r"TimeLimit|运行时间 .* 超过上限",
     "The wall-clock gate measures real time. The script may be waiting on input, network or a native call, "
     "or a single step may simply be slow. When the budget is gone the run is cut off.",
     "Find out what it is waiting on. For long jobs raise `--max-seconds`, or split the work into shorter runs."),
    (r"MemoryLimit|进程内存 .* 达到上限|内存上限",
     "The memory gate samples the process working set (RSS). A container that keeps growing "
     "(arrays only appended, caches never cleared) is rejected near the limit instead of being killed by the OS.",
     "Check whether the loop allocates without releasing; clear intermediate results, "
     "or raise `--max-memory` (in MB) explicitly."),
    (r"OutputLimit|输出已写",
     "The output gate counts every `print`. Flooding a terminal, log or pipe stalls everything downstream, "
     "so output volume has a budget too.",
     "Remove debug prints from loops. For bulk output write to a file instead, "
     "or raise `--max-output` (in KB)."),
    (r"AllocLimit|单次分配",
     "The allocation gate checks the element count before allocating (O(1), so the check itself is cheap). "
     "One huge container is refused before memory is consumed.",
     "Process in batches, or switch to an iterative/streaming form; "
     "raise `--max-alloc` if a large container is really needed."),
    (r"`print` 无括号|print 无括号",
     "print is a built-in function, not a statement keyword; the parenthesis-free form was removed in v4.0.0. "
     "Accepting it silently would evaluate two no-op expressions and report rc=0 with no output.",
     "Use `print(expr[, expr...])`, for example `print(\"hello\")` or `print(x)`."),
    (r"asm 汇编块",
     "asm is the v5.16.0 assembly layer, implemented only by the native64 backend (n64c). The interpreter and "
     "the C backend do not emit machine code, so they cannot translate it.",
     "Build with n64c, or replace the asm block with equivalent Impor statements while debugging in the interpreter."),
    (r"已删除的历史写法",
     "This form belonged to the v3.x compatibility layer and was physically removed in v4.0.0; it is not "
     "downgraded to another AST anymore.",
     "Use the single supported spelling: func -> def, let/local -> var, loop -> while true, then -> `:` or a block, "
     "unless -> if not, bare print -> print(...)."),
    (r"尚未实现（v3\.x|当前版本不支持|不再静默接受",
     "This reserved word or syntax is not implemented on the current release line. Impor rejects it explicitly "
     "instead of silently ignoring it.",
     "Remove the construct and use an implemented equivalent; do not rely on it having any effect."),
    (r"无法解析的记号",
     "This token is not allowed at this position, so the parser cannot attach it to the current construct.",
     "Check that the previous line is complete (missing comma, bracket or operator); comment this line out to isolate it."),
    (r"期望 .*得到|期望 ?[A-Z_]+|期望 ID|期望 (数字|字符串|标识符)",
     "The grammar requires a specific element here, but the current token is something else.",
     "Replace it with the required element. Common causes: a missing comma, an unclosed bracket, a misspelled keyword."),
    (r"表达式缺失|需要一个值或表达式|缺少表达式",
     "A value or expression is required here, but the statement ended early.",
     "Add a variable, literal or expression after `=`, `return`, `(` or `[`; or declare the variable first and assign later."),
    (r"头部标记|FormatError|HEADER_MARK|头部",
     "The file is missing Impor's header marker line (optional since v2.3, but explicit format checks still report it).",
     "Add `important<<DAY<<english(\"English\"):` on the first line; to just run the script, use `impor run`."),
    (r"未闭合|unclosed|缺少闭合|括号.*闭合|缺少 ?}",
     "A bracket, quote or block was not closed; the parser reached end of file still waiting for the end.",
     "Add the missing `}`, `)` or closing quote. Bracket matching in the editor locates the open position quickly."),
    (r"缩进|indent",
     "Indentation inside one block is inconsistent (often spaces mixed with tabs).",
     "Use 4 spaces per level inside a block, and left-align statements at the same level."),
    (r"未定义|NameError|未定义变量|找不到名字",
     "Impor has no implicit globals: a name must be declared with var / const / def / import before use.",
     "Declare it first (`var x = ...`) or import it; also check spelling and case."),
    (r"函数需要 .* 个参数|参数个数|CallError.*参数",
     "The number of arguments passed does not match the function definition.",
     "Pass the right number of arguments; for optional parameters give the parameter a default value."),
    (r"不是可调用对象|不可调用",
     "This expression is not a function or a class, so it cannot be called with parentheses.",
     "Check whether a variable shadows it (for example a built-in used as a variable name), and that the function is defined and imported."),
    (r"OverflowError|整数溢出|E1012",
     "The delivery layer fixes integers at int64 (-9223372036854775808 .. 9223372036854775807). "
     "Out-of-range add/sub/mul aborts instead of silently wrapping like C.",
     "Reduce the magnitude, or split the computation and check bounds. For arbitrary precision use "
     "`impor run script.impor --big` (C output is compiled as int64 and does not provide big integers)."),
    (r"ZeroDivisionError|除以 0|除数为 0|division by zero",
     "The divisor is 0, which is undefined; execution cannot continue.",
     "Guard the division (`if b != 0 { ... }`) or check whether the data source can be 0."),
    (r"IndexError|下标|越界|索引",
     "The index is outside the container (indices start at 0; -1 means the last item).",
     "Check bounds with `len(container)` first, or iterate with `for x in container` / `range(len(container))`."),
    (r"ContractError|实现 .* 缺少方法|接口 .* 未定义",
     "The class declares `implements`, but a method required by the interface is missing from the class and its bases.",
     "Implement the listed methods, or remove the interface from `implements`; declaring without implementing is now an error."),
    (r"TypeError|类型不匹配|不能将|不支持 .*类型",
     "Operand types do not match; Impor performs no implicit conversion.",
     "Convert explicitly with str() / num() / int() / float(), or fix the operand."),
    (r"ConstError|常量 .* 不可修改|只读",
     "A `const` name is read-only; assigning again would break its invariant.",
     "Declare it as `var` if it must change; otherwise assign the result to another variable."),
    (r"AssertionError|断言失败",
     "The condition after `assert` evaluated to false, so the assumption does not hold.",
     "Check the precondition; print the relevant variables before the assertion to find the divergent step."),
    (r"递归|RecursionDeep|栈溢出",
     "Recursion depth exceeded the limit; continuing would exhaust the call stack.",
     "Check that the base case is reachable, or rewrite the recursion as a loop."),
    (r"FFIArchError",
     "The interpreter and the target library have different bitness: 64-bit Python cannot load a 32-bit DLL, and vice versa.",
     "Call a 32-bit library from a 32-bit exe built by `impor build`, or build a 64-bit library with `cl` / `gcc -m64` via `--c-source`. This is not a signing problem."),
    (r"FFIAccessError",
     "The native library is not on the FFI allow-list; the list is baked at build time and cannot be extended at run time.",
     "Register the library filename in the `allow` array of `.impor/ffi_allow.json` (or set IMPOR_FFI_ALLOW, semicolon or comma separated), then rebuild."),
    (r"FFIError",
     "The native library or function is unavailable, or the FFI argument/return types do not match the signature.",
     "Confirm the library exists and the function name is correct; make argtypes match the native signature. The C backend only supports literal argtypes."),
    (r"AccessError|private 符号|不能跨文件",
     "A top-level private symbol is visible only in its own file; cross-file access is refused.",
     "Make it public (drop `private`), or provide a public forwarding function in the module."),
    (r"ValueError|值不合法|JSON 解析失败|正则无效|字节值必须",
     "The value cannot be converted to the target type, or is outside the accepted range.",
     "Check that the input is a valid number / JSON / regex; test for empty and malformed input before converting."),
    (r"ImportError|ModuleNotFound|模块 .* 未找到|导入.*失败",
     "The imported name has no matching file or package on the module search path.",
     "Check the filename (including `.impor`) and the relative path; `impor list-modules` shows what is discoverable."),
    (r"AttributeError|无属性|没有属性",
     "This object, class or instance has no such attribute.",
     "Check the spelling; instance attributes must be assigned in `__init__` before they are read."),
    (r"ScopeError|super\(\)|nonlocal",
     "This name or call is not available in the current scope.",
     "Move the code to a scope where it is allowed (for example `super()` only inside a class method), or pass the value explicitly."),
    (r"OpError|未知运算符|未知单目",
     "The operator does not apply to these operands, or the operator itself is misspelled.",
     "Check the operator and the types on both sides; use `and` / `or` / `not` for logic."),
    (r"lvalue|左值|赋值左侧",
     "The left side of an assignment must be writable: a variable, an index or an attribute.",
     "Use a declared variable on the left, or check the index / attribute expression."),
    (r"C 编译错误|tcc|C 后端",
     "The C backend rejected the generated C, usually because some Impor syntax has no C lowering rule yet.",
     "Reproduce with `impor run` for an interpreter-level diagnostic, and confirm the code stays inside the C backend subset."),
    (r"缺少 return|没有返回|must return|返回值缺失",
     "The function declares a return type or the caller needs a result, but this path returns null.",
     "Add `return expr` at the end; every branch must return, or give a default return value."),
    (r"不穷尽|non-exhaustive|match .* 缺少|未覆盖.*分支|缺少分支",
     "`match` does not cover every constructor of the ADT/enum, so a value could reach no branch.",
     "Add the missing branches; if handling is genuinely deferred, write an explicit `else` / `_` branch that raises or returns a safe value."),
    (r"重复定义|already defined|重复声明|重名",
     "The same name is declared twice in one scope; the later one silently shadows the earlier.",
     "Rename one of them; to intentionally replace, delete the old declaration or move the second into its own scope."),
    (r"类型不匹配|期望类型|期望 .* 得到 .*|type mismatch",
     "Static checking found a type that differs from the declaration, parameter or return type; Impor does not convert implicitly.",
     "Convert to the target type (num/str/bool/list/dict), or fix the declaration and the function signature."),
    (r"await|异步函数|async",
     "An async function returns a task object; using it without `await` yields the task, not the result.",
     "Add `await` at the call site, or run it through `run_tasks` / the event loop; do not await in synchronous context."),
    (r"载荷|ADT|构造子|variant|字段数量",
     "ADT constructor payload does not match the declaration (count, order or types).",
     "Match the declared payload; when destructuring with `match`, keep the field order of the declaration."),
    (r"FFI|外部函数|native|签名",
     "FFI argument or return types do not match the native signature, or this backend does not support FFI.",
     "Check arity and types against the native signature; the C backend and the self-hosted build only guarantee interpreter-side FFI."),
]

_GENERIC_WHY_EN = "Impor hit an unexpected state at this point."
_GENERIC_FIX_EN = "Check the input and state on this line; if you suspect the compiler itself, set IMPOR_DEBUG=1 for the full stack."


def explain(subject, message):
    """返回 (为什么, 修复建议)。subject 为错误类别或异常名，message 为原始信息。"""
    text = "%s: %s" % (subject or "", message or "")
    if _en():
        for pat, why, fix in _RULES_EN:
            if re.search(pat, text, re.I):
                return why, fix
        return _GENERIC_WHY_EN, _GENERIC_FIX_EN
    for pat, why, fix in _RULES:
        if re.search(pat, text, re.I):
            return why, fix
    return _GENERIC_WHY, _GENERIC_FIX


def fix_for(subject, message):
    """只要修复建议（编辑器 / REPL 这类紧凑场景用）。"""
    return explain(subject, message)[1]


_ISSUE_FIX = {
    "undefined-name": "先用 var x = ... 声明，或用 import 引入；也检查拼写与大小写。",
    "unused-variable": "删除它，或把它用在后续逻辑里；仅作调试用途时加 # impor-lint-ignore: unused-variable。",
    "unused-import": "删除这个导入，或在使用处引用它。",
    "unreachable": "删除不可达代码，或检查前面的 return / raise / 提前退出条件。",
    "type-mismatch": "按声明的类型显式转换（num/str/bool），或修正声明与函数签名。",
    "enum-nonexhaustive": "补齐缺少的枚举/ADT 分支，或显式写 else / _ 兜底。",
    "duplicate-def": "改掉重复的名字，或删除旧声明；需要覆盖时放进独立作用域。",
    "private-access": "把符号改为 public，或在定义文件里提供公开转发函数。",
    "missing-return": "在函数末尾补 return；有分支时保证每条分支都返回。",
    "async-without-await": "在调用前加 await，或把调用放进 run_tasks。",
}


_ISSUE_FIX_EN = {
    "undefined-name": "Declare it first (`var x = ...`) or import it; also check spelling and case.",
    "unused-variable": "Remove it or use it later; for debug-only values add `# impor-lint-ignore: unused-variable`.",
    "unused-import": "Remove the import, or reference it where it is needed.",
    "unreachable": "Delete the unreachable code, or check the preceding return / raise / early exit.",
    "type-mismatch": "Convert explicitly to the declared type (num/str/bool), or fix the declaration and signature.",
    "enum-nonexhaustive": "Add the missing enum/ADT branches, or write an explicit else / _ fallback.",
    "duplicate-def": "Rename one of them, or delete the old declaration; move an intentional override into its own scope.",
    "private-access": "Make the symbol public, or provide a public forwarding function in its file.",
    "missing-return": "Add `return` at the end of the function; every branch must return.",
    "async-without-await": "Add `await` at the call site, or run the call through `run_tasks`.",
}


def issue_fix(code, message):
    """静态检查（lint / LSP）用的修复建议；风格项已把推荐写法写在消息里，返回空串。"""
    if code and str(code).startswith("style-"):
        return ""
    if _en():
        return _ISSUE_FIX_EN.get(code) or explain(code, message)[1]
    return _ISSUE_FIX.get(code) or explain(code, message)[1]


# ---------------- 渲染 ----------------
def _display_width(text):
    w = 0
    for ch in text:
        o = ord(ch)
        if o == 0xFEFF or o < 32:   # BOM / 控制字符不占显示宽度
            continue
        w += 2 if o > 0x2E80 else 1
    return w


def _snippet(source_lines, line, col, context, color):
    if not source_lines or not line or not (1 <= line <= len(source_lines)):
        return []
    n = len(source_lines)
    lo = max(1, line - max(0, context))
    hi = min(n, line + max(0, context))
    gw = len(str(hi))
    out = []
    for i in range(lo, hi + 1):
        src = source_lines[i - 1]
        gutter = _paint(str(i).rjust(gw), _C_GUTTER, color)
        if i == line:
            out.append("  %s │ %s" % (gutter, src))
            col1 = max(col or 1, 1)
            disp = _display_width(src[:col1 - 1])
            carets = "^" * max(1, min(len(src) - col1 + 1, 8))
            out.append("  %s │ %s%s" % (" " * gw, " " * disp,
                                       _paint(carets, _C_CARET, color)))
        else:
            out.append("  %s │ %s" % (gutter, src))
    return out


def render_diagnostic(kind, message, line=0, col=0, source_lines=None,
                      filename=None, subject=None, hint=None,
                      why=None, fix=None, color=None, context=1,
                      code=None):
    """渲染四段式诊断。

        <kind>: 第N行 列M: <message>            ← 哪里 + 是什么
          2 │ 上文
          3 │ 出错行
            │      ^
          4 │ 下文
          为什么：...
          修复：...

    传了 hint 就用它顶替"修复"：语法层已经写好的精准建议，比通用规则更有用。
    """
    on = color_enabled(color) if not isinstance(color, bool) else color
    en = _en()
    raw = str(message or "")
    text = messages.tr(raw) if en else raw
    # 英文模式不显示半句中文：这条消息还没进词表就先留空，
    # 下面的错误码和 Why / Fix 照样能把话说清。
    if en and messages.has_cjk(text):
        text = ""
    if why is None or fix is None:
        w, f = explain(subject or kind, raw)
        why = why or w
        fix = fix or f
    if hint:
        fix = hint
    if en:
        why = messages.tr(why)
        fix = messages.tr(fix)
        if messages.has_cjk(why):
            why = _GENERIC_WHY_EN
        if messages.has_cjk(fix):
            fix = _GENERIC_FIX_EN
    if subject and (str(kind) in _RUNTIME_KINDS or str(kind) in _RUNTIME_KINDS_EN):
        code = error_code(subject)
    elif code is None and (str(kind).startswith("语法") or str(kind).startswith("Syntax")):
        code = syntax_code(raw)
    if code:
        tag = "[%s]" % code
        if not text.rstrip().endswith(tag):
            lines = text.split("\n")
            lines[0] = ("%s %s" % (lines[0], tag)).strip()
            text = "\n".join(lines)
    head = "%s: " % _paint(kind_label(kind), _C_KIND, on)
    if line:
        if en:
            pos = "line %d" % line + (", col %d" % col if col else "")
        else:
            pos = "第%d行" % line + (" 列%d" % col if col else "")
        head += _paint(pos, _C_POS, on) + ": "
    msg_lines = text.split("\n")
    head += msg_lines[0]
    if filename:
        head += "  " + _paint("· " + str(filename), _C_DIM, on)
    out = [head]
    for extra in msg_lines[1:]:
        if extra.strip():
            out.append("    " + extra.rstrip())
    out.extend(_snippet(source_lines, line, col, context, on))
    out.append("  %s %s" % (_paint(_label("为什么：", "Why:"), _C_WHY, on), why))
    out.append("  %s %s" % (_paint(_label("修复：", "Fix:"), _C_FIX, on), fix))
    if code:
        out.append("  %s docs/errors.md#%s" % (_paint(_label("文档：", "Docs:"), _C_DIM, on), code))
    return "\n".join(out)


def render_error(source_lines, line, col, kind, message):
    """旧接口（v2.8）：保持「行:列 + 源码行 + 波浪线」格式，供既有调用方使用。

    等价于 render_diagnostic(..., context=0, color=False)，但只输出三段。
    """
    on = False
    en = _en()
    text = messages.tr(message) if en else message
    if en and messages.has_cjk(text):
        text = ""
    if en:
        head = "%s: line %d%s: %s" % (kind_label(kind), line, (", col %d" % col if col else ""), text) \
            if line else "%s: %s" % (kind_label(kind), text)
    else:
        head = "%s: 第%d行%s: %s" % (kind, line, (" 列%d" % col if col else ""), message) \
            if line else "%s: %s" % (kind, message)
    out = [head]
    out.extend(_snippet(source_lines, line, col, 0, on))
    return "\n".join(out)
