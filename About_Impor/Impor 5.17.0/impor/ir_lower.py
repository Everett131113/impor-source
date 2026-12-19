# -*- coding: utf-8 -*-
"""Impor (I++) 4.7.0 —— AST → IR（lowering）。

这一层是 xlang 那条“IR 必须独立于后端”的落点：AST 只在这里被翻译一次，
之后的解释、转译、C 后端、将来的第四后端都应当从同一份 IR 下降。

本版**不替换任何现有后端**（替换是破坏性变更，需要 RFC），只提供：
  · `lower_ast()` / `lower_source()`：把 AST 降成 `IRModule`；
  · 明确的拒绝清单：不支持就抛 `UnsupportedNode`（带行号列号），不静默降级；
  · 支撑 `impor ir`（dump）与 `impor ir --run`（参考求值器执行）。

4.6.0 起，类 / 异常 / 模块导入（经 `clink` 在 AST 层拼平）都已进入覆盖范围；
4.7.0 起，`evaluate` / `cir.to_c` / `cli ir` 都会先跑 `impor/irop.py` 的三项优化。
并发内建与闭包明确拒绝。

覆盖范围见 docs/编译管线-IR-4.6.md 的“覆盖矩阵”；优化见 docs/编译管线-IR-4.7-优化.md。
"""

from . import ast_nodes as A
from .ast_nodes import BindingPattern, AdtPattern
from .ir import IRModule, IRFunction, IRClass, Instr, Lit, UnsupportedNode
from .lexer import unescape_impor

# 明确不支持的节点：名字 → 原因（用于报错文案与文档一致性）
# 并发运行时依赖真实线程调度；参考求值器是单线程，IR 后端口径不含这部分。
IR_CONCURRENCY_BUILTINS = {
    "thread_spawn", "thread_join", "thread_alive", "thread_id",
    "mutex_new", "mutex_lock", "mutex_unlock", "mutex_trylock", "mutex_free",
    "cond_new", "cond_wait", "cond_notify", "cond_notify_all", "cond_free",
}

UNSUPPORTED_REASONS = {
    "ImportNode": "模块系统在 IR 之前处理（IR 只描述单文件函数体）",
    "FromImportNode": "模块系统在 IR 之前处理（IR 只描述单文件函数体）",
    "ExportNode": "模块系统在 IR 之前处理（IR 只描述单文件函数体）",
    "MatchNode": "模式匹配等待后续 IR 建模",
    "Lambda": "闭包对象暂无 IR 表示（函数值目前只有具名函数引用）",
    "Await": "协程/调度器暂无 IR 表示",
    "Defer": "延迟块与作用域退出语义暂无 IR 表示",
    "Pipe": "管道语法尚未下降（可脱糖为 CALL，后续补）",
    "ExitScript": "exit 会直接终止进程，IR 层不做进程级控制",
    "ClsOut": "清屏依赖宿主终端，不属于纯函数语义",
}

# 复合赋值运算符 → 二元运算符
_COMPOUND_OPS = {
    "+=": "+", "-=": "-", "*=": "*", "/=": "/", "%=": "%",
    "**=": "**", "|=": "|", "&=": "&",
}


# 顶层 def 的名字 → 形参表（lower_ast 填）。函数名出现在表达式位置时要变成
# 函数值（闭包对象），所以 lowering 需要这份表。
_TOP_FUNCS = set()
_TOP_PARAMS = {}
# 嵌套 def / lambda 降出来的函数先收在这里，再由 lower_ast 挂进 module.funcs
_PENDING = []


def _trailing_defaults(ds):
    """末尾连续不为 None 的默认值个数（Impor 只允许尾部形参带默认值）。"""
    n = 0
    while n < len(ds) and ds[len(ds) - 1 - n] is not None:
        n += 1
    return n


class Lowerer:
    # 函数名 -> (形参个数, 每位的默认值表达式或 None)。由 lower_ast 预先扫好，
    # 供调用点补默认实参（默认值按调用点求值）。
    _DEF_DEFAULTS = {}
    # 顶层函数名 -> (形参个数, 每位的默认值表达式或 None)；把函数当值取用时
    # 要把尾部默认值塞进闭包，`h(2)` 少给的实参由被调方补。
    _TOP_DEFAULTS = {}
    # 类名 -> {方法名: 默认值表达式列表}；类构造 / 静态可定类的方法调用补默认实参。
    _CLASS_DEFAULTS = {}

    def __init__(self, filename=None, cls=None, parent_scopes=None,
                 nested_out=None, name_prefix=None):
        self.filename = filename
        self.cur_class = cls          # 方法体内的 super() 需要知道起始类
        self.instrs = []
        self._tmp = 0
        self._label = 0
        self._loop_stack = []     # [(continue_label, break_label)]
        # ---- 函数值 / 闭包 ----
        # _parent_scopes：外层作用域链（每层是“本层局部名集合”），用于判捕获；
        # _cap_names / _caps：本函数从外层捕获的名字（按环境槽序号）；
        # _clo_locals：本函数里已知存放函数值的局部名（调用它们走 CALLVAL）；
        # _nested_out：需要补进 module.funcs 的嵌套函数（由 lower_ast 收走）。
        self._parent_scopes = list(parent_scopes or [])
        self._cap_names = []
        self._caps = {}
        self._clo_locals = set()
        self._local_names = set()
        self._nested_out = nested_out if nested_out is not None else []
        self._name_prefix = name_prefix or ""
        self._lambda_n = 0
        # with 帧：[(返回值变量, 返回值标志变量, fin 标签)]。
        # 块体内的 return 不直接 RETURN，而是把值写进返回值变量再跳到 fin，
        # 保证 __exit__/close 一定先跑完（语义与解释器 finally 一致）。
        self._ret_stack = []
        # 变量名 -> 静态可定的类名（`var b = Box()`），给方法调用补默认实参用
        self._var_cls = {}

    # ---------- 基础 ----------
    def emit(self, op, *args, **kw):
        ins = Instr(op, args, kw.get("lineno", 0))
        self.instrs.append(ins)
        return ins

    def temp(self):
        self._tmp += 1
        return "t%d" % self._tmp

    def new_label(self, tag):
        self._label += 1
        return "L_%s_%d" % (tag, self._label)

    def unsupported(self, node, reason=""):
        name = type(node).__name__
        raise UnsupportedNode(name, getattr(node, "lineno", 0),
                              getattr(node, "col", 0), self.filename,
                              reason or UNSUPPORTED_REASONS.get(name, ""))

    # ---------- 名字 / 闭包 ----------
    def _mark_local(self, name):
        """登记本函数的局部名（含捕获名）。"""
        if name:
            self._local_names.add(name)

    def _load_name(self, name, lineno=0):
        """读一个名字：捕获名走 CAPGET，函数名走 MKCLOSURE，其余是普通 LOAD。"""
        if name in self._caps:
            dst = self.temp()
            self.emit("CAPGET", dst, Lit(self._caps[name]), lineno=lineno)
            return dst
        if name in _TOP_FUNCS:
            # 具名函数当值用（`var h = mul`）：造一个无捕获的闭包对象，
            # 顺带把尾部默认值一起装进去。
            dst = self.temp()
            ds = list((Lowerer._TOP_DEFAULTS.get(name) or (0, []))[1])
            nd = _trailing_defaults(ds)
            dvals = [self.expr(d) for d in ds[len(ds) - nd:]]
            self.emit("MKCLOSURE", dst, Lit(name),
                      Lit(len(_TOP_PARAMS.get(name, []))), Lit(nd),
                      *dvals, lineno=lineno)
            return dst
        dst = self.temp()
        self.emit("LOAD", dst, name, lineno=lineno)
        return dst

    def _free_name(self, name):
        """本函数里引用 name 时，是否要当成“外层捕获”？"""
        if name in self._caps or name in self._local_names:
            return False
        for scope in reversed(self._parent_scopes):
            if name in scope:
                return True
        return False

    def _capture(self, name, lineno=0):
        """登记一次捕获并给出它的环境槽序号。"""
        idx = self._caps.get(name)
        if idx is None:
            idx = len(self._cap_names)
            self._caps[name] = idx
            self._cap_names.append(name)
        return idx

    def _nested_function(self, name, params, body_stmts, defaults, lineno,
                         body_expr=None, name_prefix=None):
        """把嵌套 def / lambda 降成独立的 IRFunction（env 作第 0 个形参）。

        做法：先建子 Lowerer（作用域链 + 同一份 nested_out），把外层能看到的
        局部名交下去；子 Lowerer 在遇到自由名时自己登记捕获，再由这里读回。
        """
        out = self._nested_out
        child = Lowerer(self.filename, cls=self.cur_class,
                        parent_scopes=self._parent_scopes
                        + [set(self._local_names)],
                        nested_out=out,
                        name_prefix=(name if name_prefix is None
                                     else name_prefix))
        child._local_names = set(params)
        if body_expr is not None:
            val = child.expr(body_expr)
            child.emit("RETURN", val, lineno=lineno)
        else:
            child._stmts(body_stmts, implicit_return=True)
        _syn = child.emit("RETURN", Lit(None), lineno=lineno)
        _syn.synthetic = True
        # 闭包环境走运行时全局（n64 的 __env_cur），函数不多一个隐藏形参，
        # 这样顶层函数当值用与嵌套闭包的调用约定完全一致。
        fparams = list(params)
        ftypes = [""] * len(fparams)
        ds = list(defaults or [])
        nd = _trailing_defaults(ds)
        out.append(IRFunction(name, fparams, child.instrs, lineno,
                              param_types=ftypes, ndefaults=nd))
        # 捕获表：子 Lowerer 记录的第一个使用顺序就是环境槽顺序
        caps = list(child._cap_names)
        dst = self.temp()
        cap_vals = [self._load_name(c, lineno) for c in caps]
        # 只装尾部连续有默认值的那些（None 占位不能进环境）
        def_vals = [self.expr(d) for d in ds[len(ds) - nd:]]
        # 环境布局：默认值在前、捕获在后（CAPGET / 补默认值都按固定偏移取）
        self.emit("MKCLOSURE", dst, Lit(name), Lit(len(params)),
                  Lit(nd), *def_vals, *cap_vals, lineno=lineno)
        return dst, caps

    # ---------- 表达式 ----------
    def expr(self, n):
        t = type(n)
        if t is A.Lambda:
            self._lambda_n += 1
            lname = "%s$<lambda>%d" % (self._name_prefix or "fn", self._lambda_n)
            dst, _caps = self._nested_function(
                lname, list(n.params or []), [], [], n.lineno,
                body_expr=n.expr, name_prefix=lname)
            return dst
        if t is A.Num:
            return Lit(n.val)
        if t is A.Str:
            return Lit(n.val)
        if t is A.Bool:
            return Lit(bool(n.val))
        if t is A.Null:
            return Lit(None)
        if t is A.Var:
            if n.name in IR_CONCURRENCY_BUILTINS:
                raise UnsupportedNode(n.name, n.lineno, n.col, self.filename,
                                      "IR 后端口径不含线程/锁/条件变量运行时"
                                      "（参考求值器单线程、无调度语义）；"
                                      "并发请走解释器或 ctrans 后端")
            if self._free_name(n.name):
                self._capture(n.name, n.lineno)
            return self._load_name(n.name, n.lineno)
        if t is A.BinOp:
            return self._binop(n)
        if t is A.UnaryOp:
            return self._unary(n)
        if t is A.TernaryExpr:
            return self._ternary(n)
        if t is A.NewInstance:
            args = tuple(self.expr(x) for x in n.args)
            dst = self.temp()
            self.emit("NEW", dst, Lit(n.cls_name), *args, lineno=n.lineno)
            return dst
        if t is A.AttrGet:
            obj = self.expr(n.obj_expr)
            dst = self.temp()
            self.emit("GETATTR", dst, obj, Lit(n.attr_name), lineno=n.lineno)
            return dst
        if t is A.SuperCall:
            self.unsupported(n, "super 只能出现在 super().方法(...) 的接收者位置")
        if t is A.Call:
            return self._call(n)
        if t is A.ListLit:
            items = tuple(self.expr(x) for x in n.items)
            dst = self.temp()
            self.emit("LIST", dst, *items, lineno=n.lineno)
            return dst
        if t is A.DictLit:
            flat = []
            for k, v in n.kv:
                flat.append(self.expr(k))
                flat.append(self.expr(v))
            dst = self.temp()
            self.emit("DICT", dst, *flat, lineno=n.lineno)
            return dst
        if t is A.IndexGet:
            base = self.expr(n.container)
            idx = self.expr(n.idx)
            dst = self.temp()
            self.emit("INDEX", dst, base, idx, lineno=n.lineno)
            return dst
        if t is A.Slice:
            base = self.expr(n.container)
            start = self.expr(n.start) if n.start is not None else Lit(None)
            end = self.expr(n.end) if n.end is not None else Lit(None)
            step = self.expr(n.step) if n.step is not None else Lit(None)
            dst = self.temp()
            self.emit("SLICE", dst, base, start, end, step, lineno=n.lineno)
            return dst
        if t is A.FStr:
            parts = []
            ei = 0
            for kind, payload in n.parts:
                if kind == "text":
                    parts.append(Lit(unescape_impor(payload)))
                else:
                    val = self.expr(n.exprs[ei])
                    ei += 1
                    s = self.temp()
                    self.emit("TOSTR", s, val, lineno=n.lineno)
                    parts.append(s)
            dst = self.temp()
            self.emit("CONCAT", dst, *tuple(parts), lineno=n.lineno)
            return dst
        self.unsupported(n)

    def _binop(self, n):
        op = n.op
        if op in ("and", "or", "&&", "||"):
            return self._short_circuit(n)
        lhs = self.expr(n.left)
        rhs = self.expr(n.right)
        dst = self.temp()
        self.emit("BINOP", dst, op, lhs, rhs, lineno=n.lineno)
        return dst

    def _short_circuit(self, n):
        """`and` / `or` 走控制流，保证短路语义与解释器一致（不预先求值右操作数）。"""
        op = {"&&": "and", "||": "or"}.get(n.op, n.op)
        dst = self.temp()
        label_rhs = self.new_label(op + "_rhs")
        label_end = self.new_label(op + "_end")
        lhs = self.expr(n.left)
        if op == "and":
            # 左值为假 → 结果即左值
            label_false = self.new_label("and_false")
            self.emit("JUMP_IF_FALSE", lhs, label_false, lineno=n.lineno)
            rhs = self.expr(n.right)
            self.emit("MOVE", dst, rhs, lineno=n.lineno)
            self.emit("JUMP", label_end, lineno=n.lineno)
            self.emit("LABEL", label_false, lineno=n.lineno)
            self.emit("MOVE", dst, lhs, lineno=n.lineno)
            self.emit("LABEL", label_end, lineno=n.lineno)
            return dst
        # or：左值为真 → 结果即左值，否则求右值
        self.emit("JUMP_IF_FALSE", lhs, label_rhs, lineno=n.lineno)
        self.emit("MOVE", dst, lhs, lineno=n.lineno)
        self.emit("JUMP", label_end, lineno=n.lineno)
        self.emit("LABEL", label_rhs, lineno=n.lineno)
        rhs = self.expr(n.right)
        self.emit("MOVE", dst, rhs, lineno=n.lineno)
        self.emit("LABEL", label_end, lineno=n.lineno)
        return dst

    def _unary(self, n):
        val = self.expr(n.child)
        dst = self.temp()
        self.emit("UNOP", dst, n.op, val, lineno=n.lineno)
        return dst

    def _ternary(self, n):
        dst = self.temp()
        label_else = self.new_label("ternary_else")
        label_end = self.new_label("ternary_end")
        cond = self.expr(n.cond)
        self.emit("JUMP_IF_FALSE", cond, label_else, lineno=n.lineno)
        self.emit("MOVE", dst, self.expr(n.true_expr), lineno=n.lineno)
        self.emit("JUMP", label_end, lineno=n.lineno)
        self.emit("LABEL", label_else, lineno=n.lineno)
        self.emit("MOVE", dst, self.expr(n.false_expr), lineno=n.lineno)
        self.emit("LABEL", label_end, lineno=n.lineno)
        return dst

    def _call(self, n, want_value=True):
        callee = n.callee
        if isinstance(callee, A.AttrGet):
            args = tuple(self.expr(a) for a in n.args)
            dst = self.temp()
            if isinstance(callee.obj_expr, A.SuperCall):
                if not self.cur_class:
                    raise UnsupportedNode("super()", n.lineno, n.col, self.filename,
                                          "super() 只能用在类方法里")
                self.emit("SUPERCALL", dst, Lit(self.cur_class),
                          Lit(callee.attr_name), *args, lineno=n.lineno)
            else:
                objc = self._expr_class(callee.obj_expr)
                md = (Lowerer._CLASS_DEFAULTS.get(objc) or {}).get(
                    callee.attr_name) if objc else None
                if md:
                    args = self._fill_defaults(callee.attr_name, args, md,
                                               len(md), n.lineno)
                obj = self.expr(callee.obj_expr)
                self.emit("CALLMETHOD", dst, obj, Lit(callee.attr_name),
                          *args, lineno=n.lineno)
            return dst if want_value else Lit(None)
        args = tuple(self.expr(a) for a in n.args)
        if isinstance(callee, A.Var) and callee.name == "print":
            # 4.x 起 print(...) 是内建调用而不是独立语句节点；IR 里落成 PRINT 指令。
            self.emit("PRINT", *args, lineno=n.lineno)
            if not want_value:
                return Lit(None)
            dst = self.temp()
            self.emit("CONST", dst, Lit(None), lineno=n.lineno)
            return dst
        if isinstance(callee, A.Var):
            callee_op = callee.name
            cd = (Lowerer._CLASS_DEFAULTS.get(callee.name) or {}).get("__init__")
            if cd:
                args = self._fill_defaults(callee.name, args, cd, len(cd),
                                           n.lineno)
            # 形参默认值：实参不足时在调用点补上默认表达式（按调用点求值）
            sig = Lowerer._DEF_DEFAULTS.get(callee.name)
            if sig and len(args) < sig[0]:
                extra = []
                for pos in range(len(args), sig[0]):
                    d = sig[1][pos] if pos < len(sig[1]) else None
                    if d is None:
                        raise UnsupportedNode(
                            "default-param", n.lineno, n.col, self.filename,
                            "调用 %s 时缺少没有默认值的第 %d 个实参"
                            % (callee.name, pos + 1))
                    extra.append(self.expr(d))
                args = tuple(args) + tuple(extra)
        else:
            callee_op = self.expr(callee)
        dst = self.temp()
        if isinstance(callee, A.Var):
            nm = callee.name
            is_val = (nm in self._clo_locals
                      or (nm in self._local_names and nm not in _TOP_FUNCS))
            if is_val:
                # 名字里装的是函数值（闭包 / 具名函数引用 / 形参传来的函数）：
                # 目标地址要到运行期才知道，走间接调用。
                fobj = self._load_name(nm, n.lineno)
                self.emit("CALLVAL", dst, fobj, *args, lineno=n.lineno)
                return dst if want_value else Lit(None)
        else:
            # callee 本身是表达式（如 `acc(10)(5)`、立刻调用的 lambda）：间接调用
            self.emit("CALLVAL", dst, callee_op, *args, lineno=n.lineno)
            return dst if want_value else Lit(None)
        self.emit("CALL", dst, callee_op, *args, lineno=n.lineno)
        return dst if want_value else Lit(None)

    # ---------- 语句 ----------
    def stmt(self, n):
        t = type(n)
        if t is A.Assign:
            self._assign(n)
            return
        if t is A.CompoundAssign:
            self._compound_assign(n)
            return
        if t is A.Print:
            self.emit("PRINT", *tuple(self.expr(x) for x in n.items),
                      lineno=n.lineno)
            return
        if t is A.Call:
            # 裸调用语句：求值后丢弃返回值（与解释器 visit_ExprStmt 一致）
            self._call(n, want_value=False)
            return
        if t is A.ExprStmt:
            if isinstance(n.expr, A.Call):
                self._call(n.expr, want_value=False)
            elif isinstance(n.expr, A.Var) and n.expr.name == "pass":
                # `pass` 是占位语句，不产生 IR
                return
            else:
                self.expr(n.expr)
            return
        if t is A.If:
            self._if(n)
            return
        if t is A.While:
            self._while(n)
            return
        if t is A.For:
            self._for(n)
            return
        if t is A.Return:
            if self._ret_stack:
                # with 体内 return：先记值再跳去收尾，收尾完才真正返回
                rv, rm, rt = self._ret_stack[-1]
                val = self.expr(n.expr) if n.expr is not None else Lit(None)
                self.emit("STORE", rv, "local", val, lineno=n.lineno)
                self.emit("STORE", rm, "local", Lit(True), lineno=n.lineno)
                self.emit("JUMP", rt, lineno=n.lineno)
                return
            if n.expr is None:
                self.emit("RETURN", Lit(None), lineno=n.lineno)
            else:
                self.emit("RETURN", self.expr(n.expr), lineno=n.lineno)
            return
        if t is A.Break:
            if not self._loop_stack:
                raise UnsupportedNode("Break", n.lineno, n.col, self.filename,
                                      "break 不在循环内")
            self.emit("JUMP", self._loop_stack[-1][1], lineno=n.lineno)
            return
        if t is A.Continue:
            if not self._loop_stack:
                raise UnsupportedNode("Continue", n.lineno, n.col, self.filename,
                                      "continue 不在循环内")
            self.emit("JUMP", self._loop_stack[-1][0], lineno=n.lineno)
            return
        if t is A.AssertNode:
            self.emit("ASSERT", self.expr(n.cond), lineno=n.lineno)
            return
        if t is A.AttrSet:
            obj = self.expr(n.obj_expr)
            val = self.expr(n.value)
            self.emit("SETATTR", obj, Lit(n.attr_name), val, lineno=n.lineno)
            return
        if t is A.IndexSet:
            container = self.expr(n.container)
            idx = self.expr(n.idx)
            val = self.expr(n.val)
            self.emit("SETINDEX", container, idx, val, lineno=n.lineno)
            return
        if t is A.TryCatch:
            self._try(n)
            return
        if t is A.MatchNode:
            self._match(n)
            return
        if t is A.WithNode:
            self._with(n)
            return
        if t is A.Raise:
            self._raise(n)
            return
        if t is A.ExceptionDef:
            # 异常类型声明在运行期没有实体：类型名就是 raise 的字面量，
            # 这里显式降成空操作（而不是假装不支持）。
            return
        if t is A.Block:
            self._stmts(n.stmts)
            return
        if t is A.Def:
            # 嵌套 def：降成独立 IRFunction（env 作第 0 个形参），
            # 在定义位置造一个闭包对象绑到该名字上。
            fname = "%s$%s" % (self._name_prefix or "fn", n.name)
            defaults = list(getattr(n, "param_defaults", []) or [])
            dst, _caps = self._nested_function(
                fname, list(n.params or []), list(n.body or []), defaults,
                n.lineno)
            self._mark_local(n.name)
            self._clo_locals.add(n.name)
            self.emit("STORE", n.name, "local", dst, lineno=n.lineno)
            return
        self.unsupported(n)

    def _try(self, n):
        """try/catch/finally → TRY_BEGIN / CATCH_BEGIN / TRY_CLOSE 区间。

        异常边在 IR 里是显式的：后端不需要再自己猜 catch 的边界。
        类型过滤用 ERR_MATCH + JUMP_IF_FALSE；不匹配时把重抛标志置 1，
        等 finally 跑完再由 TRY_CLOSE 统一重抛（与 ctrans 的 rh 机制同构）。
        """
        tag = self.new_label("try")
        catch_lbl = self.new_label("catch")
        fin_lbl = self.new_label("fin")
        rh = "__rh_%s" % tag
        catches = list(getattr(n, "catches", None) or
                       ([(n.err_type, n.err_var, n.catch_body)]
                        if n.catch_body else []))
        self.emit("CONST", rh, Lit(0), lineno=n.lineno)
        self.emit("TRY_BEGIN", tag,
                  Lit(catch_lbl if catches else None),
                  Lit(fin_lbl), rh, lineno=n.lineno)
        self._stmts(n.body)
        self.emit("TRY_END", tag, lineno=n.lineno)
        if catches:
            self.emit("LABEL", catch_lbl, lineno=n.lineno)
            for i, (et, ev, body) in enumerate(catches):
                last = (i == len(catches) - 1)
                self.emit("CATCH_BEGIN", tag, ev or "__err", lineno=n.lineno)
                if et:
                    dst = self.temp()
                    self.emit("ERR_MATCH", dst, Lit(et), lineno=n.lineno)
                    nomatch = self.new_label("catch_nomatch")
                    self.emit("JUMP_IF_FALSE", dst, nomatch, lineno=n.lineno)
                    self._stmts(body)
                    self.emit("JUMP", fin_lbl, lineno=n.lineno)
                    self.emit("LABEL", nomatch, lineno=n.lineno)
                    if last:
                        # 没有通配 catch：不匹配就记下重抛标志，finally 后重抛
                        self.emit("STORE", rh, "local", Lit(1), lineno=n.lineno)
                else:
                    # 通配 catch（无类型）：直接接管
                    self._stmts(body)
                    self.emit("JUMP", fin_lbl, lineno=n.lineno)
            self.emit("CATCH_END", tag, lineno=n.lineno)
        self.emit("LABEL", fin_lbl, lineno=n.lineno)
        if n.finally_body:
            self._stmts(n.finally_body)
        self.emit("TRY_CLOSE", tag, rh, lineno=n.lineno)

    def _with(self, n):
        """with 表达式 as 名字 → WITH_ENTER / 异常区间 / WITH_FINISH。

        收尾（__exit__ 或 close）必须无条件执行，所以块体整体包在异常区间里：
        正常路径由 TRY_END 跳到 fin，异常路径由展开机制跳到 catch 再到 fin。
        return 走返回值变量 + 跳 fin，保证收尾先于返回。
        """
        tag = self.new_label("with")
        catch_lbl = self.new_label("with_catch")
        fin_lbl = self.new_label("with_fin")
        skip_lbl = self.new_label("with_ret")
        n_id = self._label
        rh = "__wrh_%d" % n_id
        excf = "__wex_%d" % n_id
        rv = "__wv_%d" % n_id
        rm = "__wm_%d" % n_id
        obj = self.expr(n.expr)
        entered = self.temp()
        self.emit("WITH_ENTER", entered, obj, lineno=n.lineno)
        if n.name:
            self.emit("STORE", n.name, "local", entered, lineno=n.lineno)
        self.emit("CONST", rh, Lit(0), lineno=n.lineno)
        self.emit("CONST", excf, Lit(False), lineno=n.lineno)
        self.emit("CONST", rm, Lit(False), lineno=n.lineno)
        self.emit("CONST", rv, Lit(0), lineno=n.lineno)
        self.emit("TRY_BEGIN", tag, Lit(catch_lbl), Lit(fin_lbl), rh,
                  lineno=n.lineno)
        self._ret_stack.append((rv, rm, fin_lbl))
        self._stmts(n.body)
        self._ret_stack.pop()
        self.emit("TRY_END", tag, lineno=n.lineno)
        self.emit("LABEL", catch_lbl, lineno=n.lineno)
        self.emit("STORE", excf, "local", Lit(True), lineno=n.lineno)
        self.emit("LABEL", fin_lbl, lineno=n.lineno)
        self.emit("WITH_FINISH", obj, excf, lineno=n.lineno)
        self.emit("JUMP_IF_FALSE", rm, skip_lbl, lineno=n.lineno)
        self.emit("RETURN", rv, lineno=n.lineno)
        self.emit("LABEL", skip_lbl, lineno=n.lineno)

    def _match(self, n):
        """match/switch → 等值比较 + 条件跳转链（模式只支持字面量/枚举常量/绑定）。

        绑定模式 `case v` 恒成立：把主语写进变量 v，然后进分支。
        """
        subj = self.expr(n.subject)
        end = self.new_label("match_end")
        for pattern, body in n.cases:
            if isinstance(pattern, BindingPattern):
                if pattern.name:
                    self.emit("STORE", pattern.name, "local", subj, lineno=n.lineno)
                self._stmts(body)
                self.emit("JUMP", end, lineno=n.lineno)
                continue
            if isinstance(pattern, AdtPattern):
                raise UnsupportedNode("AdtPattern", n.lineno, n.col, self.filename,
                                      "IR 暂不支持带载荷 ADT 模式")
            cond = self.temp()
            pat_val = self.expr(pattern)
            self.emit("BINOP", cond, "==", subj, pat_val, lineno=n.lineno)
            nxt = self.new_label("match_next")
            self.emit("JUMP_IF_FALSE", cond, nxt, lineno=n.lineno)
            self._stmts(body)
            self.emit("JUMP", end, lineno=n.lineno)
            self.emit("LABEL", nxt, lineno=n.lineno)
        if n.elseb is not None:
            self._stmts(n.elseb)
        self.emit("LABEL", end, lineno=n.lineno)

    def _raise(self, n):
        if n.cause_expr is not None:
            raise UnsupportedNode("Raise(from)", n.lineno, n.col, self.filename,
                                  "IR 暂不支持 raise ... from 的因果链")
        typ = Lit(n.exc_type_name or "Error")
        msg = self.expr(n.msg_expr) if n.msg_expr is not None else Lit("")
        self.emit("RAISE", typ, msg, lineno=n.lineno)

    def _assign(self, n):
        scope = getattr(n, "scope", "local") or "local"
        if scope == "const":
            scope = "local"     # const 的只读校验留在语义层，IR 里等价于声明
        value = self.expr(n.expr)
        # v7.4 类型标注参与运行语义：`var a: float = 1` 的初值按 float 定型，
        # 后续 `set a = 3` 也会因目标槽为浮点而被强转（n64 / imporc 共用口径）。
        ann = (getattr(n, "type_ann", "") or "").replace(" ", "").lower()
        if (ann in ("float", "float32", "float64") and scope in ("local", "update")
                and isinstance(value, Lit) and isinstance(value.value, int)
                and not isinstance(value.value, bool)):
            value = Lit(float(value.value))
        self._mark_local(n.name)
        cls = self._expr_class(n.expr)
        if cls:
            self._var_cls[n.name] = cls
        elif scope == "local":
            self._var_cls.pop(n.name, None)
        self.emit("STORE", n.name, scope, value, lineno=n.lineno)

    def _expr_class(self, e):
        """静态判断一个表达式构造的是哪个类的实例（只认直接构造）。"""
        if isinstance(e, A.NewInstance):
            return getattr(e, "cls_name", None)
        if isinstance(e, A.Call) and isinstance(e.callee, A.Var):
            if e.callee.name in Lowerer._CLASS_DEFAULTS:
                return e.callee.name
        if isinstance(e, A.Var):
            return self._var_cls.get(e.name)
        return None

    def _fill_defaults(self, name, args, defaults, sz, lineno):
        """实参不足时在调用点补默认表达式（默认值按调用点求值）。"""
        if not defaults or len(args) >= sz:
            return args
        out = list(args)
        for pos in range(len(args), sz):
            d = defaults[pos] if pos < len(defaults) else None
            if d is None:
                return args
            out.append(self.expr(d))
        return tuple(out)

    def _compound_assign(self, n):
        if n.op not in _COMPOUND_OPS:
            raise UnsupportedNode("复合赋值 %s" % n.op, n.lineno, n.col,
                                  self.filename, "未知复合运算符")
        dst = self.temp()
        self.emit("LOAD", dst, n.name, lineno=n.lineno)
        rhs = self.expr(n.expr)
        out = self.temp()
        self.emit("BINOP", out, _COMPOUND_OPS[n.op], dst, rhs, lineno=n.lineno)
        self.emit("STORE", n.name, "update", out, lineno=n.lineno)

    def _if(self, n):
        label_end = self.new_label("if_end")
        branches = [(n.cond, n.body)] + list(n.elseifs or [])
        for cond, body in branches:
            label_next = self.new_label("if_next")
            self.emit("JUMP_IF_FALSE", self.expr(cond), label_next,
                      lineno=getattr(cond, "lineno", n.lineno))
            self._stmts(body)
            self.emit("JUMP", label_end, lineno=n.lineno)
            self.emit("LABEL", label_next, lineno=n.lineno)
        if n.elseb:
            self._stmts(n.elseb)
        self.emit("LABEL", label_end, lineno=n.lineno)

    def _while(self, n):
        label_cond = self.new_label("while_cond")
        label_end = self.new_label("while_end")
        self.emit("LABEL", label_cond, lineno=n.lineno)
        self.emit("JUMP_IF_FALSE", self.expr(n.cond), label_end, lineno=n.lineno)
        self._loop_stack.append((label_cond, label_end))
        try:
            self._stmts(n.body)
        finally:
            self._loop_stack.pop()
        self.emit("JUMP", label_cond, lineno=n.lineno)
        self.emit("LABEL", label_end, lineno=n.lineno)

    def _for(self, n):
        label_cond = self.new_label("for_cond")
        label_end = self.new_label("for_end")
        iterable = self.expr(n.iter_expr)
        it = self.temp()
        self.emit("ITER", it, iterable, lineno=n.lineno)
        self.emit("LABEL", label_cond, lineno=n.lineno)
        item = self.temp()
        self.emit("ITER_NEXT", item, it, label_end, lineno=n.lineno)
        self.emit("STORE", n.var, "loop", item, lineno=n.lineno)
        self._loop_stack.append((label_cond, label_end))
        try:
            self._stmts(n.body)
        finally:
            self._loop_stack.pop()
        self.emit("JUMP", label_cond, lineno=n.lineno)
        self.emit("LABEL", label_end, lineno=n.lineno)

    def _stmts(self, stmts, implicit_return=False):
        stmts = list(stmts or [])
        for i, s in enumerate(stmts):
            if (implicit_return and i == len(stmts) - 1
                    and isinstance(s, A.ExprStmt)
                    and not (isinstance(s.expr, A.Var) and s.expr.name == "pass")):
                # 对齐解释器：函数末行的裸表达式即隐式返回值
                self.emit("RETURN", self.expr(s.expr), lineno=s.lineno)
                continue
            if (implicit_return and i == len(stmts) - 1
                    and isinstance(s, A.Call)
                    and not (isinstance(s.callee, A.Var)
                             and s.callee.name == "print")):
                # 末行是调用语句（解析器把它落成 A.Call 而不是 ExprStmt）：
                # 同样把它的返回值当作隐式返回值；print 例外（返回 nil）。
                self.emit("RETURN", self._call(s, want_value=True),
                          lineno=s.lineno)
                continue
            self.stmt(s)


def lower_function(node, filename=None, cls=None):
    """把顶层 `def`（或类方法）降成 `IRFunction`。

    `cls` 非空时是类方法：参数表首位补 `self`，并标记 is_method，
    让 C 后端按 (Obj *self, Val *args) 包装。
    """
    nested = _PENDING
    lw = Lowerer(filename, cls=cls, nested_out=nested,
                 name_prefix=(node.name if not cls else "%s$%s" % (cls, node.name)))
    params = list(node.params or [])
    lw._local_names = set(params)
    # 模块链接（clink）已经把 self 放到方法形参最前面了，这里别再加一遍：
    # 重复的 self 会让实参错位（w 读到 h 的寄存器、h 读到栈垃圾）。
    if cls and not (params and params[0] == "self"):
        params = ["self"] + params
    body = list(node.body or [])
    lw._stmts(body, implicit_return=True)
    _syn = lw.emit("RETURN", Lit(None), lineno=getattr(node, "lineno", 0))
    _syn.synthetic = True
    ptypes = list(getattr(node, "param_types", []) or [])
    if cls and len(ptypes) < len(params):
        ptypes = [""] * (len(params) - len(ptypes)) + ptypes
    # 尾部默认值个数：闭包调用时被调方据此补缺省实参
    ds = list(getattr(node, "param_defaults", []) or [])
    if ds and len(ds) == len(list(node.params or [])) + 1:
        ds = ds[1:]          # 方法：解析器多塞了一个 self 的 None 占位
    nd = 0 if cls else _trailing_defaults(ds)
    return IRFunction(node.name, params, lw.instrs,
                      getattr(node, "lineno", 0), is_method=bool(cls),
                      param_types=ptypes,
                      ret_type=getattr(node, "ret_type", "") or "",
                      ndefaults=nd)


def lower_class(node, filename=None):
    """类定义 → IRClass：方法进 methods，字段声明进字段初始化段。

    字段可以用两种写法声明：`var x = 0`（struct/class 常见）与
    `set self.x = ...`（等价，早期写法）。
    """
    cls = node.cls_name
    methods = []
    field_body = []
    for s in node.body:
        if isinstance(s, A.Def):
            methods.append(lower_function(s, filename, cls=cls))
        elif isinstance(s, A.Assign):
            # 类体里的 `var x = 默认值`：字段声明 + 默认值
            lw = Lowerer(filename, cls=cls)
            val = lw.expr(s.expr)
            lw.emit("SETATTR", "self", Lit(s.name), val, lineno=s.lineno)
            field_body.extend(lw.instrs)
        elif isinstance(s, A.AttrSet) and isinstance(s.obj_expr, A.Var) \
                and s.obj_expr.name == "self":
            lw = Lowerer(filename, cls=cls)
            val = lw.expr(s.value)
            lw.emit("SETATTR", "self", Lit(s.attr_name), val, lineno=s.lineno)
            field_body.extend(lw.instrs)
        elif isinstance(s, A.ExprStmt) and isinstance(s.expr, A.Var) \
                and s.expr.name == "pass":
            continue
        else:
            raise UnsupportedNode(type(s).__name__, getattr(s, "lineno", 0),
                                  getattr(s, "col", 0), filename,
                                  "类体只支持方法定义与字段声明（var x = ...）")
    return IRClass(cls, node.base_name or None, methods, field_body, node.lineno)


_IMPORT_NODES = ("ImportNode", "FromImportNode")


def _has_imports(node):
    """递归检查 AST 里是否还有 import / export 语句。"""
    for v in vars(node).values():
        if isinstance(v, A.AST):
            if type(v).__name__ in _IMPORT_NODES:
                return True
            if _has_imports(v):
                return True
        elif isinstance(v, list):
            for x in v:
                if isinstance(x, A.AST):
                    if type(x).__name__ in _IMPORT_NODES:
                        return True
                    if _has_imports(x):
                        return True
                elif isinstance(x, tuple):
                    for y in x:
                        if isinstance(y, A.AST) and _has_imports(y):
                            return True
    return False


def link_ast(ast, filename=None):
    """4.6：IR 的模块导入下沉——复用 C 后端的 clink，把 use/import 在 AST 层面拼平。"""
    from .clink import link_modules, LinkError
    try:
        return link_modules(ast, source_name=filename or "<ir>")
    except LinkError as e:
        raise UnsupportedNode("import", 0, 0, filename, "模块链接失败：%s" % e)


def lower_ast(ast, filename=None):
    """把模块级 AST（`Block`）降成 `IRModule`。"""
    if _has_imports(ast):
        ast = link_ast(ast, filename)
    module = IRModule(filename)
    stmts = list(getattr(ast, "stmts", []) or [])
    # 形参默认值表：调用点补默认实参要用（先扫一遍顶层 def）
    defaults_map = {}
    for s in stmts:
        if isinstance(s, A.Def):
            ds = list(getattr(s, "param_defaults", []) or [])
            defaults_map[s.name] = (len(s.params), ds,
                                    {m.name: list(getattr(m, "param_defaults", []) or [])
                                     for m in (s.body or []) if isinstance(m, A.Def)})
            Lowerer._TOP_DEFAULTS[s.name] = (len(s.params), ds)
            if any(d is not None for d in ds):
                Lowerer._DEF_DEFAULTS[s.name] = (len(s.params), ds)
        elif isinstance(s, A.ClassDef):
            md = {}
            for m in (s.body or []):
                if not isinstance(m, A.Def):
                    continue
                ds = list(getattr(m, "param_defaults", []) or [])
                # 解析器给方法多塞了一个 self 的 None 占位（params 里没有 self）
                if ds and len(ds) == len(getattr(m, "params", []) or []) + 1:
                    ds = ds[1:]
                if any(d is not None for d in ds):
                    md[m.name] = ds
            if md:
                Lowerer._CLASS_DEFAULTS[s.cls_name] = md
    _TOP_FUNCS.clear()
    _TOP_PARAMS.clear()
    for s in stmts:
        if isinstance(s, A.Def):
            _TOP_FUNCS.add(s.name)
            _TOP_PARAMS[s.name] = list(s.params or [])
    del _PENDING[:]
    for s in stmts:
        if isinstance(s, A.Def):
            module.funcs.append(lower_function(s, filename))
        elif isinstance(s, A.ClassDef):
            module.classes.append(lower_class(s, filename))
    lw = Lowerer(filename, nested_out=_PENDING, name_prefix="__main__")
    main_body = [s for s in stmts if not isinstance(s, (A.Def, A.ClassDef))]
    lw._stmts(main_body)
    _msyn = lw.emit("RETURN", Lit(None), lineno=0)
    _msyn.synthetic = True
    module.main = IRFunction("__main__", [], lw.instrs, 0, is_main=True)
    # 嵌套 def / lambda 降出来的函数挂到模块上（同名去重，顺序保持定义顺序）
    have = {fn.name for fn in module.funcs}
    for fn in _PENDING:
        if fn.name not in have:
            module.funcs.append(fn)
            have.add(fn.name)
    del _PENDING[:]
    return module


def lower_source(body, filename=None):
    """解析 + lowering 一步到位；`body` 应为已去掉文件头声明的源码正文。"""
    from .interpreter import parse_source
    return lower_ast(parse_source(body, filename), filename)
