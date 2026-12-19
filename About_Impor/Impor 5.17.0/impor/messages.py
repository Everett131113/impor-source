# -*- coding: utf-8 -*-
"""Message translation for the human-facing layer (English-first, v5.17.x).

Source strings in the interpreter/parser/CLI are Chinese. In English mode we
translate them here, at the single choke point, instead of rewriting 1,500
`raise` sites. Translation quality is raised over time by adding entries; an
entry that is missing degrades to the English error code + explanation, never
to a half-Chinese sentence.

Design
------
* `_EXACT`    whole messages whose wording matters (long, explanatory ones).
* `_PHRASES`  fragments, longest-match-first. Chinese concatenates without
              spaces, so English fragments carry their own spacing.
* Quoted spans ('...', "...", `...`) are left untouched: they are user data
              (identifiers, keys, literals), not prose.

Public: tr(text), has_cjk(text), stats().
"""

import re

from . import lang

_CJK = re.compile(r"[\u4e00-\u9fff]")

# Full messages: exact wording, no fragment stitching.
_EXACT = {
    "表达式缺失（该处需要一个值或表达式）":
        "missing expression (a value or expression is required here)",
    "不支持该左值赋值（赋值左侧必须是变量、下标或属性）":
        "this assignment target is not supported (the left side must be a variable, an index or an attribute)",
    "不支持该左值复合赋值":
        "this compound assignment target is not supported",
    "整数溢出：超出 64 位有符号整数范围":
        "integer overflow: outside the signed 64-bit range",
    "递归过深：超出解释器栈上限（默认约 3200 层，可用 --max-depth 调整）。请改用循环/迭代实现，或减少递归深度":
        "recursion too deep: the interpreter stack limit was reached (about 3200 frames by default; see --max-depth). "
        "Rewrite it as a loop, or reduce the recursion depth",
    "yield 收集超过 %d 项。Impor 的 yield 是即时收集，不是惰性流，写不出无限序列；要边算边用，请用回调或分页参数":
        "yield collected more than %d items. Impor's yield collects eagerly; it is not a lazy stream, so an infinite "
        "sequence cannot be expressed. Use a callback or paged arguments to process values as they are produced",
    "yield 只能写在函数体里；顶层 yield 没有接收者":
        "yield is only valid inside a function body; a top-level yield has no receiver",
    "asm 汇编块只由 native64 后端（n64c）编译，解释器与 C 后端不实现":
        "asm blocks are compiled only by the native64 backend (n64c); the interpreter and the C backend do not implement them",
    "defer 需要块写法 `defer { ... }`；示例：defer { close(f) }（在当前作用域退出时执行，后写先执行）":
        "defer requires a block: `defer { ... }`, for example `defer { close(f) }`. "
        "It runs when the current scope exits, last registered first",
    "改写成 defer { close(f) }；延迟执行的是整个代码块，不是一次普通函数调用。":
        "Rewrite it as `defer { close(f) }`. The whole block is deferred, not a single function call",
    "改写成 defer { close(f) }；延迟执行的是整个代码块，不是一次普通函数调用":
        "Rewrite it as `defer { close(f) }`. The whole block is deferred, not a single function call",
    "`print` 无括号写法是 v4.0.0 已删除的历史写法":
        "`print` without parentheses was removed in v4.0.0",
    "改用唯一写法：print(表达式[, 表达式...])；例如 print(\"hello\")。":
        "Use the only supported form: `print(expr[, expr...])`, for example `print(\"hello\")`",
    "raise 后面要写「异常类型(消息)」，例如 raise 我的错误(\"出事了\")；不能直接抛数字或字符串——那样 catch 分不清是哪一类错误":
        "raise needs an exception type and a message, for example `raise MyError(\"boom\")`. "
        "Throwing a bare number or string is rejected: catch could not tell which kind of error it is",
    "未找到（既无 .impor 模块/包，也不是可导入的 Python 模块）":
        "not found (no .impor module or package, and not an importable Python module)",
    "不能将字符串与数字相加（请用 to_str() 显式转换）":
        "cannot add a string and a number (use to_str() to convert explicitly)",
    "重复声明（const 只能声明一次）":
        "duplicate declaration (const can only be declared once)",
    "match 缺少枚举 %s 的分支：%s（补 case 或 else）":
        "match is missing branches for enum %s: %s (add a case or an else branch)",
    "多行字符串没有匹配的结束引号":
        "multi-line string has no matching closing quote",
    "多行注释 /* 没有匹配的 */":
        "multi-line comment /* has no matching */",
    "`%s` 是 v4.0.0 已删除的历史写法":
        "`%s` was removed in v4.0.0",
    "改写成 %s":
        "rewrite it as %s",
    "改用唯一写法：%s":
        "use the only supported form: %s",
    "（设 IMPOR_DEBUG=1 可查看完整调试栈）":
        "(set IMPOR_DEBUG=1 to see the full stack)",
    "（设 IMPOR_DEBUG=1 可查看调试栈）":
        "(set IMPOR_DEBUG=1 to see the stack)",
    "改写为 defer { close(f) }；延迟执行的是整个代码块，不是一次普通函数调用。":
        "Rewrite it as `defer { close(f) }`. The whole block is deferred, not a single function call",
    "async 只能修饰函数声明（async def 名称(...)）":
        "async can only modify a function declaration (`async def name(...)`)",
    "have 后面要跟类型名，例如 x have int":
        "have must be followed by a type name, for example `x have int`",
    "列表推导式尚未实现（v3.9 计划）":
        "list comprehensions are not implemented yet (planned for v3.9)",
    "字典推导式尚未实现（v3.9 计划）":
        "dict comprehensions are not implemented yet (planned for v3.9)",
    "abstract 只能修饰类或方法":
        "abstract can only modify a class or a method",
    "sealed 只能修饰类（sealed class 名称）":
        "sealed can only modify a class (`sealed class Name`)",
    "override 只能修饰方法（override def 名称(...)）":
        "override can only modify a method (`override def name(...)`)",
    "struct 体内只能声明字段（var 字段名 = 默认值）":
        "a struct body may only declare fields (`var name = default`)",
    "match 块内需要 case 分支":
        "a match block needs at least one case branch",
}

# Sentence templates for messages assembled by concatenation (`"函数需要" + n +
# "个参数，给了" + m + "个"`). A template wins over fragment stitching because
# it can reorder and drop the Chinese measure word.
def _re_prefixed(name_en):
    """把「<异常名>: <中文正文>」整条翻掉；没有前缀就只出正文。
    渲染层传进来的是 f"{e.name}: {e.msg}"，所以模板必须容忍前缀。"""
    def sub(m):
        head = m.group(1)
        body = name_en(m)
        return ("%s: %s" % (head, body)) if head else body
    return sub


_TEMPLATES = [
    (re.compile(r"^(?:([\w ]+?):\s*)?(num|to_float|to_num) 不是合法数字（不做部分解析）：(.+)$"),
     _re_prefixed(lambda m: "%s is not a valid number (no partial parsing): %s" % (m.group(2), m.group(3)))),
    (re.compile(r"^(?:([\w ]+?):\s*)?(num|to_float|to_num) 的入参是空字符串，里面没有数字$"),
     _re_prefixed(lambda m: "%s got an empty string: there is no number in it" % m.group(2))),
    (re.compile(r"^(?:([\w ]+?):\s*)?(num|to_float|to_num) 只能吃数字或数字字符串$"),
     _re_prefixed(lambda m: "%s only accepts numbers or numeric strings" % m.group(2))),
    (re.compile(r"^(?:([\w ]+?):\s*)?(num|to_float|to_num) 不接受 bool；要 0/1 就写 int\(x\)$"),
     _re_prefixed(lambda m: "%s does not accept bool; write int(x) to get 0/1" % m.group(2))),
    (re.compile(r"^(?:([\w ]+?):\s*)?类型不可比较：(.+?) 与 (.+?)$"),
     _re_prefixed(lambda m: "types are not comparable: %s and %s" % (m.group(2), m.group(3)))),
    (re.compile(r"^(?:([\w ]+?):\s*)?算术运算不接受 bool 操作数（左边 (.+?)，右边 (.+?)）$"),
     _re_prefixed(lambda m: "arithmetic does not accept bool operands (left %s, right %s)"
                  % (m.group(2), m.group(3)))),
    (re.compile(r"^函数需要\s*(.+?)\s*个参数，给了\s*(.+?)\s*个$"),
     r"function expects \1 arguments, got \2"),
    (re.compile(r"^构造函数需要\s*(.+?)\s*个参数，给了\s*(.+?)\s*个$"),
     r"constructor expects \1 arguments, got \2"),
    (re.compile(r"^未定义变量\s+(.+)$"), r"undefined variable \1"),
    (re.compile(r"^变量\s+(.+?)\s*未定义$"), r"variable \1 is not defined"),
    (re.compile(r"^(.+?)\s*未定义$"), r"\1 is not defined"),
    (re.compile(r"^(.+?)\s*不是可调用对象$"), r"\1 is not callable"),
    (re.compile(r"^(.+?)\s*下标越界.*$"), r"\1: index out of range"),
    (re.compile(r"^下标越界.*$"), "index out of range"),
    (re.compile(r"^(.+?)\s*属性不存在.*$"), r"\1: attribute does not exist"),
    (re.compile(r"^(.+?)\s*键不存在.*$"), r"\1: key does not exist"),
]

# Fragments. Chinese has no word spacing, so each English fragment carries the
# spaces it needs when concatenated with numbers or other fragments.
_PHRASES = [
    ("表达式缺失（该处需要一个值或表达式）", "missing expression (a value or expression is required here)"),
    ("不支持该左值赋值（赋值左侧必须是变量、下标或属性）",
     "this assignment target is not supported (the left side must be a variable, an index or an attribute)"),
    ("不支持该左值赋值", "this assignment target is not supported"),
    ("不支持该左值复合赋值", "this compound assignment target is not supported"),
    ("代码块缺少 } 闭合（检查大括号是否成对）",
     "code block is missing its closing }; check that braces are balanced"),
    ("代码块缺少 } 闭合", "code block is missing its closing }"),
    ("泛型参数表未闭合：缺少 `>`", "unclosed generic parameter list: missing `>`"),
    ("泛型参数必须是标识符，例如 def max<T>(a: T, b: T) -> T",
     "generic parameters must be identifiers, for example `def max<T>(a: T, b: T) -> T`"),
    ("泛型约束（如 <T: int>）尚未实现；v4.2 只支持无约束类型参数",
     "generic constraints such as `<T: int>` are not implemented; v4.2 supports unconstrained parameters only"),
    ("泛型参数 %r 重复声明", "generic parameter %r is declared twice"),
    ("的载荷字段缺少 ) 闭合", "payload field is missing its closing )"),
    ("的载荷字段", "payload field"),
    ("模式 %s.%s 需要 %d 个字段绑定，给了 %d 个",
     "pattern %s.%s needs %d field bindings, got %d"),
    ("尚未实现（v3.x 计划）", "not implemented yet (planned for v3.x)"),
    ("尚未实现（v3.x 计划）；不再静默接受或执行", "not implemented yet (planned for v3.x); it is no longer accepted silently"),
    ("尚未实现", "not implemented yet"),
    ("当前版本不支持", "not supported in this version"),
    ("无法解析的记号", "unparseable token"),
    ("无法开始的语句", "a statement cannot start here"),
    ("表达式缺失", "missing expression"),
    ("多行字符串没有匹配的结束引号", "multi-line string has no matching closing quote"),
    ("多行注释 /* 没有匹配的 */", "multi-line comment /* has no matching */"),
    ("asm 汇编块只由 native64 后端（n64c）编译，解释器与 C 后端不实现",
     "asm blocks are compiled only by the native64 backend (n64c); the interpreter and the C backend do not implement them"),
    ("用 n64c 编译：n64c 源.impor 产物.exe", "compile with n64c: n64c source.impor output.exe"),
    ("整数溢出：超出 64 位有符号整数范围", "integer overflow: outside the signed 64-bit range"),
    ("Impor 调用深度超过 %d 层（--max-depth）", "Impor call depth exceeded %d (--max-depth)"),
    ("正在加载中，无法 reload", "is still loading and cannot be reloaded"),
    ("相对导入（from . / from ..）仅允许在包内使用",
     "relative imports (from . / from ..) are only allowed inside a package"),
    ("相对导入超出包层级（", "relative import goes above the package root ("),
    ("super() 只能在类方法中使用", "super() can only be used inside a class method"),
    ("export 只能在模块文件中使用", "export can only be used in a module file"),
    ("yield 只能写在函数体里；顶层 yield 没有接收者", "yield is only valid inside a function body; a top-level yield has no receiver"),
    ("defer 不在函数或模块作用域内", "defer is not inside a function or module scope"),
    ("defer 体内不能使用 return / break / continue",
     "return / break / continue cannot be used inside a defer body"),
    ("defer 体内不能使用", "cannot be used inside a defer body: "),
    ("nonlocal：找不到外层局部变量 '", "nonlocal: no enclosing local variable named '"),
    ("未声明；首次赋值请写 `var", "' is not declared; use `var ...` for the first assignment"),
    ("have 的类型名未知：%s", "unknown type name in have: %s"),
    ("重复拼接的字符串/数组", "repeated string/array concatenation"),
    ("未知单目运算符", "unknown unary operator"),
    ("未知运算符", "unknown operator"),
    ("不是用户自定义异常类型", "is not a user-defined exception type"),
    ("的 private 成员，只能在类内部访问", " is a private member and can only be accessed inside its class"),
    ("的 protected 成员，只能在本类或子类中访问", " is protected and can only be accessed in this class or a subclass"),
    ("的 private 符号，不能跨文件访问", " is a private symbol and cannot be accessed across files"),
    ("的 private 符号，不能跨文件导入", " is private and cannot be imported across files"),
    ("未找到（既无 .impor 模块/包，也不是可导入的 Python 模块）",
     "not found (no .impor module or package, and not an importable Python module)"),
    ("导入 imporai 失败:", "failed to import imporai: "),
    ("导入模块", "importing module "),
    ("export 了不存在的名字:", "exported a name that does not exist: "),
    ("没有导出", "does not export "),
    ("不是接口/类", "is not an interface/class"),
    ("不是可调用对象", "is not callable"),
    ("这个值没有属性", "this value has no attribute"),
    ("对象无属性", "object has no attribute"),
    ("实例无属性", "instance has no attribute"),
    ("父类无属性", "parent class has no attribute"),
    ("类无属性", "class has no attribute"),
    ("不能给", "cannot set attributes on a "),
    ("类型的值设置属性", " value"),
    ("不是类", "is not a class"),
    ("缺少方法：", "missing methods: "),
    ("异常的消息用 .msg，不是 .message", "use .msg for exception messages, not .message"),
    ("检查拼写与大小写；类字段要先在类里声明",
     "check spelling and case; class fields must be declared in the class first"),
    ("不能将字符串与数字相加（请用 to_str() 显式转换）",
     "cannot add a string and a number (use to_str() to convert explicitly)"),
    ("不可修改（const 只读）", "cannot be modified (const is read-only)"),
    ("重复声明（const 只能声明一次）", "duplicate declaration (const can only be declared once)"),
    ("重复声明", "duplicate declaration"),
    ("至少需要一个成员", "at least one member is required"),
    ("至少需要一个字段", "at least one field is required"),
    ("函数需要", "function expects "),
    ("构造函数需要", "constructor expects "),
    ("个参数，给了", " arguments, got "),
    ("需要 %d 个参数，实际 %d 个", "expects %d arguments, got %d"),
    ("参数 %d 需要 %s，实际 %s", "argument %d expects %s, got %s"),
    ("有抽象成员（", " has abstract members ("),
    ("），类本身要写成 abstract class ", "); the class must be declared as abstract class "),
    ("把值改成 %s 类型，或去掉/放宽左侧类型标注",
     "change the value to %s, or remove/relax the annotation on the left"),
    ("期望", "expected "),
    ("，得到", ", got "),
    ("，但得到", ", but got "),
    ("成员", "member"),
    ("字段", "field"),
    ("变量", "variable"),
    ("未定义", "is not defined"),
    ("未找到", "not found"),
    ("未加载", "not loaded"),
    ("常量", "constant"),
    ("断言失败", "assertion failed"),
    ("字典取键用 [", "index a dict with ["),
    ("，不是 .", "], not ."),
    ("是模块", "is a module"),
    ("接口", "interface"),
    ("实现", "implementation"),
    ("无法解析", "cannot parse"),
    ("未知命令: ", "unknown command: "),
    ("未知子命令: ", "unknown subcommand: "),
    ("（设 IMPOR_DEBUG=1 可查看完整调试栈）", "(set IMPOR_DEBUG=1 to see the full stack)"),
    ("（设 IMPOR_DEBUG=1 可查看调试栈）", "(set IMPOR_DEBUG=1 to see the stack)"),
    ("下标越界", "index out of range"),
    ("未定义变量", "undefined variable"),
    ("属性不存在", "attribute does not exist"),
    ("键不存在", "key does not exist"),
    ("泛型参数表未闭合：缺少 ", "unclosed generic parameter list: missing "),
    ("不支持的匹配模式", "unsupported match pattern"),
    ("enum 需要大括号块或缩进块", "enum needs a brace block or an indented block"),
    ("enum 缺少缩进块结束", "enum is missing the end of its indented block"),
    ("enum 缺少 } 闭合", "enum is missing its closing }"),
    ("带载荷的 enum 成员", "enum member with payload"),
    ("不能指定整数值", "cannot take an integer value"),
    ("的值必须是整数字面量", " value must be an integer literal"),
    ("已保留（v2.18 预留，语义将在后续版本实现）",
     "is reserved (since v2.18; the semantics arrive in a later version)"),
    ("后面必须跟声明（class / def / 字段）",
     "must be followed by a declaration (class / def / field)"),
    ("只能修饰类、方法或字段，不能修饰这条语句",
     "can only modify a class, method or field, not this statement"),
    ("from 后需要模块名", "a module name is required after from"),
    ("重复", "duplicate "),
    ("没有成员", "has no members"),
    ("缺少缩进块结束", "is missing the end of its indented block"),
    ("[PASS] 语法", "[PASS] syntax"),
    ("[PASS] 导入（", "[PASS] imports ("),
    ("个模块，无缺失、无循环）", " modules, none missing, no cycles)"),
    ("[PASS] 类型", "[PASS] types"),
    ("[PASS] 格式", "[PASS] format"),
    ("[WARN] 格式未达标（可用 impor fmt 自动修复）", "[WARN] formatting is off (run `impor fmt` to fix)"),
    ("已格式化", "already formatted"),
    ("已格式化输出到: ", "formatted output written to: "),
    ("已格式化: ", "formatted: "),
    ("行超长（", " is too long ("),
    ("未格式化", "not formatted"),
    ("缺少头部标记", "missing header marker"),
    ("插值段不是完整表达式", "the interpolation segment is not a complete expression"),
    ("缺少 ) 闭合", "is missing its closing )"),
    ("模块 ", "module "),
    ("接口 ", "interface "),
    ("不支持 ", "does not support "),
    ("未知参数", "unknown argument"),
    ("已中断（KeyboardInterrupt）", "interrupted (KeyboardInterrupt)"),
    ("内部错误现场已写入 %s", "internal error report written to %s"),
    ("用法：", "usage: "),
    ("用法:", "usage:"),
    ("文件不存在", "file not found"),
    ("文件未找到", "file not found"),
    ("目录不存在", "directory not found"),
    ("缺少参数", "missing argument"),
    ("参数错误", "invalid argument"),
    ("运行失败", "run failed"),
    ("编译失败", "compile failed"),
    ("构建失败", "build failed"),
    ("检查失败", "check failed"),
    ("测试失败", "test failed"),
    ("语法错误", "syntax error"),
    ("运行错误", "runtime error"),
    ("类型错误", "type error"),
    ("警告", "warning"),
    ("错误", "error"),
    ("提示", "hint"),
    ("成功", "ok"),
    ("完成", "done"),
    ("跳过", "skipped"),
    ("共 %d 个", "%d total"),
    ("耗时", "elapsed"),
]

_PHRASES.sort(key=lambda kv: len(kv[0]), reverse=True)

_QUOTES = ("'", '"', "`")


def has_cjk(text):
    return bool(_CJK.search(text or ""))


def _translate_plain(text):
    if not text:
        return text
    out = []
    i = 0
    n = len(text)
    while i < n:
        for zh, en in _PHRASES:
            if text.startswith(zh, i):
                out.append(en)
                i += len(zh)
                break
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def _cleanup(text):
    lead = text[:len(text) - len(text.lstrip())]
    text = re.sub(r"[ \t]{2,}", " ", text)
    text = re.sub(r"[ \t]+([,.;:!?])", r"\1", text)
    text = re.sub(r"\(\s+", "(", text)
    text = re.sub(r"\s+\)", ")", text)
    text = re.sub(r"\[\s+", "[", text)
    text = text.replace(" ,", ",").replace(" .", ".")
    return lead + text.strip()


def tr(text):
    """Translate a human-facing string to the active language.

    In Chinese mode the text is returned unchanged. Quoted spans are preserved
    verbatim because they usually carry user data (names, keys, literals).
    """
    if not text or not isinstance(text, str) or lang.is_zh():
        return text
    exact = _EXACT.get(text)
    if exact is not None:
        return exact
    for pat, repl in _TEMPLATES:
        if pat.match(text):
            return pat.sub(repl, text)

    parts = []
    buf = []
    quote = None
    for ch in text:
        if quote:
            buf.append(ch)
            if ch == quote:
                quote = None
            continue
        if ch in _QUOTES:
            parts.append(_translate_plain("".join(buf)))
            buf = []
            buf.append(ch)
            quote = ch
            continue
        buf.append(ch)
    parts.append(_translate_plain("".join(buf)))
    return _cleanup("".join(parts))


def stats():
    """(exact entries, phrase entries) — used by the coverage report."""
    return len(_EXACT), len(_PHRASES)
