# -*- coding: utf-8 -*-
"""assert 失败时的条件回显（v5.17.1）。

旧版 assert 失败只给「第 N 行 列 M: 断言失败」，多层函数复用后看不出是哪个
assert、更看不出哪个操作数不合预期。这里做两件事：

1. 把条件表达式反向渲染成源码文本；
2. 若条件是「纯表达式」（不含函数调用 / new / lambda），把两侧的值也算出来附上。

纯表达式求值没有副作用，所以可以安全地再算一遍；含调用的一律只显示文本，
宁可少给信息也不重复执行有副作用的代码。
"""

from .ast_nodes import (
    Num, Str, Bool, Null, Var, BinOp, UnaryOp, AttrGet, IndexGet, Call,
    ListLit, DictLit, TernaryExpr, Slice, NewInstance, Lambda,
)

CMP_OPS = ("==", "!=", "<", ">", "<=", ">=")
LOGIC_OPS = ("and", "or")
# 运算符优先级：只在子表达式优先级更低（或右侧同级的 - / /）时加括号
PREC = {"or": 1, "and": 2, "==": 3, "!=": 3, "<": 3, ">": 3, "<=": 3, ">=": 3,
        "+": 4, "-": 4, "*": 5, "/": 5, "%": 5}
MAX_TEXT = 160      # 表达式文本上限
MAX_PART = 60       # 单个值的展示上限
MAX_ITEMS = 6       # 容器最多展示几项


def _num(v):
    try:
        if isinstance(v, float):
            return ("%g" % v)
        return str(v)
    except Exception:
        return "?"


def _trunc(t, n=MAX_TEXT):
    t = str(t)
    return t if len(t) <= n else t[:n - 1] + "…"


def _quote(s):
    s = str(s)
    if len(s) > MAX_PART:
        s = s[:MAX_PART - 1] + "…"
    return '"' + s.replace('"', '\\"') + '"'


def expr_src(node):
    """把表达式节点渲染成源码文本（尽力而为，认不出的给 <表达式>）。"""
    try:
        if isinstance(node, Num):
            return _num(node.val)
        if isinstance(node, Str):
            return _quote(node.val)
        if isinstance(node, Bool):
            return "true" if node.val else "false"
        if isinstance(node, Null):
            return "null"
        if isinstance(node, Var):
            return node.name
        if isinstance(node, AttrGet):
            return expr_src(node.obj_expr) + "." + node.attr_name
        if isinstance(node, IndexGet):
            return expr_src(node.container) + "[" + expr_src(node.idx) + "]"
        if isinstance(node, Slice):
            a = expr_src(node.container)
            s = expr_src(node.start) if node.start is not None else ""
            e = expr_src(node.end) if node.end is not None else ""
            if node.step is not None:
                return a + "[" + s + ":" + e + ":" + expr_src(node.step) + "]"
            return a + "[" + s + ":" + e + "]"
        if isinstance(node, BinOp):
            op = node.op
            p = PREC.get(op, 9)
            left = expr_src(node.left)
            right = expr_src(node.right)
            if isinstance(node.left, BinOp) and PREC.get(node.left.op, 9) < p:
                left = "(" + left + ")"
            if isinstance(node.right, BinOp):
                rp = PREC.get(node.right.op, 9)
                if rp < p or (rp == p and op in ("-", "/", "%")):
                    right = "(" + right + ")"
            if op in LOGIC_OPS:
                return left + " " + op + " " + right
            return left + " " + op + " " + right
        if isinstance(node, UnaryOp):
            if node.op == "not":
                return "not " + expr_src(node.child)
            return str(node.op) + expr_src(node.child)
        if isinstance(node, Call):
            args = ", ".join(expr_src(a) for a in node.args)
            return expr_src(node.callee) + "(" + args + ")"
        if isinstance(node, NewInstance):
            args = ", ".join(expr_src(a) for a in node.args)
            return "new " + node.cls_name + "(" + args + ")"
        if isinstance(node, ListLit):
            return "[" + ", ".join(expr_src(i) for i in node.items) + "]"
        if isinstance(node, DictLit):
            parts = []
            for kv in node.kv:
                if isinstance(kv, (tuple, list)) and len(kv) == 2:
                    parts.append(expr_src(kv[0]) + ": " + expr_src(kv[1]))
                else:
                    parts.append(expr_src(kv))
            return "{" + ", ".join(parts) + "}"
        if isinstance(node, TernaryExpr):
            return expr_src(node.cond) + " ? " + expr_src(node.true_expr) + " : " + expr_src(node.false_expr)
    except Exception:
        pass
    return "<表达式>"


def is_pure(node):
    """不含调用 / new / lambda 的表达式才算纯（可安全重算）。"""
    if isinstance(node, (Call, NewInstance, Lambda)):
        return False
    if isinstance(node, BinOp):
        return is_pure(node.left) and is_pure(node.right)
    if isinstance(node, UnaryOp):
        return is_pure(node.child)
    if isinstance(node, AttrGet):
        return is_pure(node.obj_expr)
    if isinstance(node, IndexGet):
        return is_pure(node.container) and is_pure(node.idx)
    if isinstance(node, Slice):
        for p in (node.container, node.start, node.end, node.step):
            if p is not None and not is_pure(p):
                return False
        return True
    if isinstance(node, ListLit):
        return all(is_pure(i) for i in node.items)
    if isinstance(node, DictLit):
        for kv in node.kv:
            if isinstance(kv, (tuple, list)) and len(kv) == 2:
                if not is_pure(kv[0]) or not is_pure(kv[1]):
                    return False
            elif not is_pure(kv):
                return False
        return True
    if isinstance(node, TernaryExpr):
        return is_pure(node.cond) and is_pure(node.true_expr) and is_pure(node.false_expr)
    return True


def fmt_val(v):
    """把运行值渲染成短文本。"""
    try:
        if isinstance(v, bool):
            return "true" if v else "false"
        if v is None:
            return "null"
        if isinstance(v, (int, float)):
            return _num(v)
        if isinstance(v, str):
            return _quote(v)
        if isinstance(v, (list, tuple)):
            items = [fmt_val(x) for x in list(v)[:MAX_ITEMS]]
            more = "…" if len(v) > MAX_ITEMS else ""
            return "[" + ", ".join(items) + more + "]"
        if isinstance(v, dict):
            return "{…" + str(len(v)) + " 项}"
    except Exception:
        pass
    return "<" + type(v).__name__ + ">"


def _collect(cond, out, top=True):
    """收集值得单独展示的子表达式。

    顶层比较式拆成左右两侧（`wih.rows == 4*hsz` 想知道两侧各是多少）；
    逻辑式（and/or/not）的操作数整块展示（`x > 0 and x < 10` 要的是两个判断的结果，
    不是把 0 和 10 拆出来）。
    """
    if isinstance(cond, BinOp) and cond.op in CMP_OPS:
        if top:
            out.append(cond.left)
            out.append(cond.right)
        else:
            out.append(cond)
    elif isinstance(cond, BinOp) and cond.op in LOGIC_OPS:
        _collect(cond.left, out, False)
        _collect(cond.right, out, False)
    elif isinstance(cond, UnaryOp) and cond.op == "not":
        _collect(cond.child, out, False)
    else:
        out.append(cond)


def probe_parts(cond, interp):
    """取出可安全展示的 (源码, 值) 列表；比较式给左右两侧，逻辑式给每个操作数。

    字面量（数字/字符串/true/false/null）不展示——文本里已经写着了，再报一遍只是噪音。
    """
    cands = []
    _collect(cond, cands)
    out = []
    seen = set()
    for c in cands:
        if isinstance(c, (Num, Str, Bool, Null)):
            continue
        if not is_pure(c):
            continue
        src = expr_src(c)
        if src in seen:
            continue
        try:
            val = interp.visit(c)
        except Exception:
            continue
        seen.add(src)
        out.append((src, fmt_val(val)))
    return out


def assert_message(cond, interp):
    """拼出「断言失败：条件（左=值，右=值）」这样的完整消息。"""
    src = _trunc(expr_src(cond))
    msg = "断言失败：" + src
    parts = probe_parts(cond, interp)
    if parts:
        msg += "（" + "，".join(k + "=" + v for k, v in parts) + "）"
    return _trunc(msg, MAX_TEXT + MAX_PART * 2)