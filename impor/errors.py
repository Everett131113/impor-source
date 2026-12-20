# -*- coding: utf-8 -*-
"""
Impor (I++) 的异常定义。

词法和语法错误统一成 ImporSyntaxError，带文件名、行号、列号，外加一条 hint
说明该怎么改。继承 SyntaxError 是为了让老的 except SyntaxError、
assertRaises(SyntaxError) 继续有效。

运行时错误统一成 ImporRuntimeError。解释器把 Python 底层异常包成它再往外抛，
位置取脚本的 lineno/col，不漏 Python 堆栈。

用户自己 raise 的异常不在这里，走 ImporException 家族。

CLI 显示错误时给 文件:行:列、出错那行源码、波浪线和修复建议。
内部堆栈只在 IMPOR_DEBUG=1 且确实撞上没预料到的 bug 时才打。
"""


class ImporSyntaxError(SyntaxError):
    """词法 / 语法错误。

    继承 SyntaxError 是为了兼容老写法，多出来的字段负责定位和修复建议。
    hint 是一句给人看的话，例如"字符串缺少结束引号"。
    source_line 由 CLI 填，用来把波浪线对齐到出错的位置。
    """

    def __init__(self, message, lineno=0, col=0, filename=None, hint=None,
                 source_line=None):
        super().__init__(message)
        self.msg = message
        self.lineno = lineno
        self.col = col
        self.filename = filename
        self.hint = hint
        self.source_line = source_line

    def __str__(self):
        from . import lang, messages
        if lang.is_en():
            pos = f"line {self.lineno}" + (f", col {self.col}" if self.col else "")
            return f"{pos}: {messages.tr(self.msg)}"
        pos = f"第{self.lineno}行" + (f" 列{self.col}" if self.col else "")
        return f"{pos}: {self.msg}"


class ImporRuntimeError(Exception):
    """运行时错误的基类。

    解释器把底层 Python 异常包成它（或它的子类）再抛，位置用脚本的 lineno/col。
    """

    def __init__(self, name, msg, lineno=0, col=0, filename=None, cause=None):
        super().__init__(f"{name}: {msg}")
        self.name = name
        self.msg = msg
        self.lineno = lineno
        self.col = col
        self.filename = filename
        self.cause = cause

    def __str__(self):
        return f"{self.name}: {self.msg}"


# 给新手看的一句话修复建议，按语法场景分类
HINTS = {
    "expect": "检查是否缺少该语法成分（漏写关键字、括号或逗号未闭合）",
    "expr_missing": "该处需要一个值或表达式，检查是否漏写变量/字面量",
    "unclosed_block": "检查代码块是否缺少闭合符号（} 或缩进块结束）",
    "unclosed_str": "字符串缺少结束引号，检查引号是否成对",
    "unclosed_comment": "多行注释 /* 缺少匹配的 */，检查注释是否闭合",
    "indent": "检查缩进是否一致（同一代码块缩进需相同，勿混用空格/Tab）",
    "stmt_start": "该记号无法开始一条语句，检查是否漏写关键字或前一行是否完整",
    "lvalue": "赋值左侧必须是变量、下标或属性（不支持该左值赋值）",
}

# 英文版，语言默认显示这一面；这是新用户第一个错误会看到的话，所以写短、可照做
HINTS_EN = {
    "expect": "A required part of the syntax is missing (keyword, bracket, or comma).",
    "expr_missing": "A value or expression is required here; check for a missing variable or literal.",
    "unclosed_block": "A code block is not closed (missing `}` or a dedent).",
    "unclosed_str": "The string has no closing quote; check that quotes are paired.",
    "unclosed_comment": "The multi-line comment /* has no matching */.",
    "indent": "Keep indentation consistent inside a block; do not mix spaces and tabs.",
    "stmt_start": "This token cannot start a statement; check the previous line and for a missing keyword.",
    "lvalue": "The left side of an assignment must be a variable, an index, or an attribute.",
}


def hint_for(kind):
    """按场景取一条修复建议；没有这个场景就给 None。"""
    from . import lang
    table = HINTS_EN if lang.is_en() else HINTS
    return table.get(kind)
