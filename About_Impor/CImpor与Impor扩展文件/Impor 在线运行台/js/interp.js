/* Impor 浏览器运行台 —— 求值器 + 内建函数 + std 模块
 * 纯浏览器可运行，无任何外部依赖；同时可在 Node 下加载做回归测试。
 */
(function (global) {
  'use strict';
  var IM = global.Impor = global.Impor || {};

  // ============ 值模型 ============
  function Float(v) { this.v = v; }
  Float.prototype.__float = true;
  function isFloat(x) { return x instanceof Float; }
  function isNum(x) { return typeof x === 'number' || isFloat(x); }
  function nval(x) { return isFloat(x) ? x.v : x; }

  function IDict() { this.map = new Map(); }
  IDict.prototype.size = function () { return this.map.size; };
  IDict.prototype.get = function (k) { var e = this.map.get(keyId(k)); return e ? e[1] : undefined; };
  IDict.prototype.has = function (k) { return this.map.has(keyId(k)); };
  IDict.prototype.set = function (k, v) { this.map.set(keyId(k), [k, v]); };
  IDict.prototype.keys = function () { return Array.from(this.map.values()).map(function (e) { return e[0]; }); };
  IDict.prototype.vals = function () { return Array.from(this.map.values()).map(function (e) { return e[1]; }); };

  function keyId(k) {
    if (typeof k === 'string') return 's:' + k;
    if (typeof k === 'number') return 'n:' + k;
    if (isFloat(k)) return 'n:' + k.v;
    if (k === true) return 'n:1';
    if (k === false) return 'n:0';
    if (k === null || k === undefined) return 'z:';
    return 'o:' + objectId(k);
  }
  var _oid = 0;
  function objectId(o) { if (!o.__id) { o.__id = ++_oid; } return o.__id; }

  function IFunc(name, params, body, closure, cls) {
    this.name = name; this.params = params; this.body = body; this.closure = closure; this.cls = cls || null;
  }
  function Native(name, fn) { this.name = name; this.nativeFn = fn; }
  function Bound(fn, self) { this.fn = fn; this.self = self; }

  function IClass(name, superClass) {
    this.name = name; this.superClass = superClass || null;
    this.fields = []; this.methods = new Map();
  }
  IClass.prototype.findMethod = function (n) {
    if (this.methods.has(n)) return this.methods.get(n);
    return this.superClass ? this.superClass.findMethod(n) : null;
  };
  IClass.prototype.collectFields = function () {
    var base = this.superClass ? this.superClass.collectFields() : [];
    return base.concat(this.fields);
  };

  function IInstance(cls) {
    this.cls = cls; this.fields = new Map();
  }
  function IEnum(name) { this.name = name; this.members = new Map(); }
  function IModule(name) { this.name = name; this.props = new Map(); }

  function ImporError(type, msg, cause) {
    var e = new Error(msg);
    e.imporName = type;
    e.msg = msg;
    e.cause = cause === undefined ? null : cause;
    e.stack = [];
    return e;
  }

  function truthy(v) {
    if (v === null || v === undefined) return false;
    if (v === false) return false;
    if (v === true) return true;
    if (isFloat(v)) return v.v !== 0;
    if (typeof v === 'number') return v !== 0;
    if (typeof v === 'string') return v.length > 0;
    if (Array.isArray(v)) return v.length > 0;
    if (v instanceof IDict) return v.map.size > 0;
    return true;
  }

  function floatStr(x) {
    if (!isFinite(x)) return x > 0 ? 'inf' : (x < 0 ? '-inf' : 'nan');
    var s = String(x);
    if (s.indexOf('.') < 0 && s.indexOf('e') < 0 && s.indexOf('E') < 0) s += '.0';
    return s;
  }

  function toStr(v) {
    if (v === null || v === undefined) return 'none';
    if (v === true) return 'True';
    if (v === false) return 'False';
    if (isFloat(v)) return floatStr(v.v);
    if (typeof v === 'number') return String(v);
    if (typeof v === 'string') return v;
    if (Array.isArray(v)) return '[' + v.map(repr).join(', ') + ']';
    if (v instanceof IDict) {
      var parts = [];
      v.map.forEach(function (pair) { parts.push(repr(pair[0]) + ': ' + repr(pair[1])); });
      return '{' + parts.join(', ') + '}';
    }
    if (v instanceof IInstance) return '<' + v.cls.name + ' 实例>';
    if (v instanceof IFunc || v instanceof Native || v instanceof Bound) return '<func ' + (v.name || (v.fn && v.fn.name) || '') + '>';
    if (v instanceof IClass) return '<class ' + v.name + '>';
    if (v instanceof IModule) return '<module ' + v.name + '>';
    if (v instanceof IEnum) return '<enum ' + v.name + '>';
    return String(v);
  }

  function repr(v) {
    if (typeof v === 'string') return '"' + v + '"';
    return toStr(v);
  }

  function chars(s) { return Array.from(s); }

  function typeName(v) {
    if (v === null || v === undefined) return 'none';
    if (typeof v === 'boolean') return 'bool';
    if (typeof v === 'number') return 'int';
    if (isFloat(v)) return 'float';
    if (typeof v === 'string') return 'str';
    if (Array.isArray(v)) return 'list';
    if (v instanceof IDict) return 'dict';
    if (v instanceof IInstance) return 'instance';
    if (v instanceof IFunc || v instanceof Native || v instanceof Bound) return 'func';
    if (v instanceof IClass) return 'class';
    if (v instanceof IModule) return 'module';
    if (v instanceof IEnum) return 'enum';
    return 'object';
  }

  // ============ 环境 ============
  function Env(parent) { this.vars = new Map(); this.parent = parent || null; }
  Env.prototype.declare = function (n, v) { this.vars.set(n, v); };
  Env.prototype.findOwner = function (n) {
    var e = this;
    while (e) { if (e.vars.has(n)) return e; e = e.parent; }
    return null;
  };
  Env.prototype.get = function (n) {
    var e = this.findOwner(n);
    if (!e) throw ImporError('NameError', "名字未定义：'" + n + "'");
    return e.vars.get(n);
  };
  Env.prototype.set = function (n, v) {
    var e = this.findOwner(n);
    if (e) e.vars.set(n, v);
    else this.vars.set(n, v);
  };

  // ============ 控制流信号 ============
  function RetSig(v) { this.v = v; }
  function BrkSig() { }
  function ContSig() { }
  function ExitSig(code) { this.code = code; }

  // ============ 求值器 ============
  function Interp(opts) {
    opts = opts || {};
    this.out = [];
    this.errOut = [];
    this.maxSteps = opts.maxSteps || 60 * 1000 * 1000;
    this.maxMs = opts.maxMs || 4000;
    this.steps = 0;
    this.startTime = Date.now();
    this.globals = new Env(null);
    this.installedEnvs = [];
    this.depth = 0;
    this.maxDepth = 3000;
    this.ctxStack = [];
    this.excTypes = new Map();
    this.enums = new Map();
    this.classes = new Map();
    this.inputProvider = opts.input || null;
    installTypes(this);
    installBuiltins(this);
    installStd(this);
  }

  Interp.prototype.tick = function () {
    this.steps++;
    if (this.steps % 2048 === 0) {
      if (Date.now() - this.startTime > this.maxMs) {
        throw ImporError('TimeoutError', '运行超时（' + (this.maxMs / 1000) + ' 秒），可能是死循环');
      }
      if (this.steps > this.maxSteps) {
        throw ImporError('TimeoutError', '执行步数超限（' + this.maxSteps + ' 步），可能是死循环');
      }
    }
  };

  Interp.prototype.frame = function (name, line) {
    this.frames = this.frames || [];
    this.frames.push({ name: name || '<模块>', line: line || 0 });
    return this.frames.length;
  };

  Interp.prototype.run = function (ast) {
    var ctx = { defers: [] };
    this.ctxStack.push(ctx);
    this.frames = [];
    try {
      var r = this.execBlock(ast.body, this.globals);
      return { ok: true, out: this.out.join(''), value: r.v, steps: this.steps };
    } catch (e) {
      if (e instanceof ExitSig) {
        return { ok: true, out: this.out.join(''), value: null, exitCode: e.code };
      }
      throw e;
    } finally {
      this.runDefers(ctx);
      this.ctxStack.pop();
    }
  };

  Interp.prototype.runDefers = function (ctx) {
    while (ctx.defers.length) {
      var d = ctx.defers.pop();
      try { this.execBlock(d.body, d.env); } catch (err) { /* defer 中异常静默 */ }
    }
  };

  Interp.prototype.execBlock = function (list, env) {
    var last = null, isExpr = false;
    for (var i = 0; i < list.length; i++) {
      this.tick();
      var r = this.exec(list[i], env);
      if (r && r.__expr) { last = r.v; isExpr = true; }
      else isExpr = false;
    }
    return { v: last, expr: isExpr };
  };

  Interp.prototype.exec = function (st, env) {
    if (!st) return null;
    switch (st.k) {
      case 'ExprStmt': return { __expr: true, v: this.eval(st.expr, env) };
      case 'VarDecl': {
        for (var i = 0; i < st.vars.length; i++) {
          var vv = st.vars[i].init ? this.eval(st.vars[i].init, env) : null;
          env.declare(st.vars[i].name, vv);
        }
        return null;
      }
      case 'Assign': {
        var val;
        if (st.op === '=') val = this.eval(st.value, env);
        else {
          var cur = this.readTarget(st.target, env);
          var rhs = this.eval(st.value, env);
          val = this.binop(st.op.charAt(0), cur, rhs);
        }
        var old = null;
        if (st.postfix) old = this.readTarget(st.target, env);
        this.assignTo(st.target, val, env, st.scope);
        return st.postfix ? { __expr: true, v: old } : null;
      }
      case 'If': {
        var c = this.eval(st.cond, env);
        if (truthy(c)) return this.execBlock(st.body, env);
        for (var j = 0; j < st.elifs.length; j++) {
          if (truthy(this.eval(st.elifs[j].cond, env))) return this.execBlock(st.elifs[j].body, env);
        }
        if (st.elseBody) return this.execBlock(st.elseBody, env);
        return null;
      }
      case 'While': {
        while (truthy(this.eval(st.cond, env))) {
          this.tick();
          try { this.execBlock(st.body, env); }
          catch (e) { if (e instanceof BrkSig) break; if (e instanceof ContSig) continue; throw e; }
        }
        return null;
      }
      case 'DoWhile': {
        do {
          this.tick();
          try { this.execBlock(st.body, env); }
          catch (e) { if (e instanceof BrkSig) break; if (e instanceof ContSig) { } else throw e; }
          var cond = truthy(this.eval(st.cond, env));
          if (st.until ? cond : !cond) break;
        } while (true);
        return null;
      }
      case 'ForIn': {
        var it = this.eval(st.iter, env);
        var items = this.iterItems(it);
        for (var k = 0; k < items.length; k++) {
          this.tick();
          env.declare(st.name, items[k]);
          try { this.execBlock(st.body, env); }
          catch (e) { if (e instanceof BrkSig) break; if (e instanceof ContSig) continue; throw e; }
        }
        return null;
      }
      case 'ForC': {
        this.exec(st.init, env);
        while (truthy(this.eval(st.cond, env))) {
          this.tick();
          try { this.execBlock(st.body, env); }
          catch (e) { if (e instanceof BrkSig) break; if (e instanceof ContSig) { } else throw e; }
          this.exec(st.step, env);
        }
        return null;
      }
      case 'FuncDef': {
        var fn = new IFunc(st.name, st.params, st.body, env, null);
        env.declare(st.name, fn);
        this.globals.declare(st.name, fn);
        return null;
      }
      case 'ClassDef': return this.defClass(st, env);
      case 'StructDef': return this.defStruct(st, env);
      case 'EnumDef': return this.defEnum(st, env);
      case 'ExceptionDef': {
        var t = { __excType: true, name: st.name };
        this.excTypes.set(st.name, t);
        env.declare(st.name, t);
        this.globals.declare(st.name, t);
        return null;
      }
      case 'Try': {
        try {
          this.execBlock(st.body, env);
        } catch (e) {
          if (e instanceof RetSig || e instanceof BrkSig || e instanceof ContSig || e instanceof ExitSig) throw e;
          var handled = false;
          for (var ci = 0; ci < st.catches.length; ci++) {
            var cc = st.catches[ci];
            if (this.matchExc(cc.type, e)) {
              if (cc.name) {
                var prev = env.vars.has(cc.name) ? { had: true, v: env.vars.get(cc.name) } : { had: false };
                env.declare(cc.name, this.asExc(e));
                try { this.execBlock(cc.body, env); }
                finally {
                  if (!prev.had) env.vars.delete(cc.name); else env.vars.set(cc.name, prev.v);
                }
              } else {
                this.execBlock(cc.body, env);
              }
              handled = true;
              break;
            }
          }
          if (!handled) throw e;
        } finally {
          if (st.finallyBody) this.execBlock(st.finallyBody, env);
        }
        return null;
      }
      case 'Raise': return this.doRaise(st, env);
      case 'Return': throw new RetSig(st.value ? this.eval(st.value, env) : null);
      case 'Break': throw new BrkSig();
      case 'Continue': throw new ContSig();
      case 'Match': return this.execMatch(st, env);
      case 'Import': return this.doImport(st, env);
      case 'FromImport': return this.doFromImport(st, env);
      case 'Use': return this.doUse(st, env);
      case 'Export': return null;
      case 'Defer': {
        var ctx = this.ctxStack[this.ctxStack.length - 1];
        if (ctx) ctx.defers.push({ body: st.body, env: env });
        return null;
      }
      case 'Assert': {
        if (!truthy(this.eval(st.cond, env))) throw ImporError('AssertionError', '断言失败');
        return null;
      }
      case 'Pass': return null;
      case 'Exit': throw new ExitSig(0);
      default:
        throw ImporError('RuntimeError', '未知语句类型：' + st.k);
    }
  };

  Interp.prototype.asExc = function (e) {
    if (e && e.__excObj) return e;
    if (e && e.imporName) return e;
    var x = ImporError('RuntimeError', String(e && e.message || e));
    x.__excObj = true;
    return x;
  };

  Interp.prototype.matchExc = function (type, e) {
    if (!type) return true;
    if (type === 'Exception' || type === 'Error') return true;
    if (e && e.imporName) return e.imporName === type;
    return false;
  };

  Interp.prototype.doRaise = function (st, env) {
    var cause = st.cause ? this.eval(st.cause, env) : null;
    if (!st.exc) throw ImporError('RuntimeError', '手动抛出的异常', cause);
    var exc = this.eval(st.exc, env);
    if (exc && exc.__madeExc) {
      if (cause !== null) exc.cause = cause;
      throw exc;
    }
    if (exc && exc.__excType) {
      var e2 = ImporError(exc.name, exc.name, cause);
      e2.__excObj = true;
      throw e2;
    }
    if (exc && exc.imporName) throw exc;
    var msg = toStr(exc);
    var e3 = ImporError('RuntimeError', msg, cause);
    throw e3;
  };

  Interp.prototype.execMatch = function (st, env) {
    var v = this.eval(st.value, env);
    for (var i = 0; i < st.cases.length; i++) {
      var c = st.cases[i];
      var pat = c.pattern;
      if (pat.k === 'Var') {
        if (pat.name === '_') return this.execBlock(c.body, env);
        env.declare(pat.name, v);
        return this.execBlock(c.body, env);
      }
      var pv = this.eval(pat, env);
      if (looseEq(pv, v)) return this.execBlock(c.body, env);
    }
    if (st.elseBody) return this.execBlock(st.elseBody, env);
    return null;
  };

  Interp.prototype.defClass = function (st, env) {
    var sup = null;
    if (st.superName) {
      sup = env.get(st.superName);
      if (!(sup instanceof IClass)) throw ImporError('TypeError', '父类不是类：' + st.superName);
    }
    var cls = new IClass(st.name, sup);
    this.classes.set(st.name, cls);
    env.declare(st.name, cls);
    this.globals.declare(st.name, cls);
    var prevCtxClass = this.curClass;
    this.curClass = cls;
    try {
      for (var i = 0; i < st.body.length; i++) {
        var s = st.body[i];
        if (s.k === 'VarDecl') {
          for (var j = 0; j < s.vars.length; j++) {
            var init = s.vars[j].init ? this.eval(s.vars[j].init, env) : null;
            cls.fields.push({ name: s.vars[j].name, init: init });
          }
        } else if (s.k === 'FuncDef') {
          cls.methods.set(s.name, new IFunc(s.name, s.params, s.body, env, cls));
        } else if (s.k === 'ClassDef' || s.k === 'StructDef') {
          this.exec(s, env);
        }
      }
    } finally {
      this.curClass = prevCtxClass;
    }
    return null;
  };

  Interp.prototype.defStruct = function (st, env) {
    var cls = new IClass(st.name, null);
    cls.isStruct = true;
    for (var i = 0; i < st.fields.length; i++) {
      var f = st.fields[i];
      cls.fields.push({ name: f.name, init: f.init ? this.eval(f.init, env) : null });
    }
    this.classes.set(st.name, cls);
    env.declare(st.name, cls);
    this.globals.declare(st.name, cls);
    return null;
  };

  Interp.prototype.defEnum = function (st, env) {
    var en = new IEnum(st.name);
    for (var i = 0; i < st.members.length; i++) en.members.set(st.members[i].name, st.members[i].value);
    this.enums.set(st.name, en);
    env.declare(st.name, en);
    this.globals.declare(st.name, en);
    return null;
  };

  function looseEq(a, b) {
    if (a === b) return true;
    if (isNum(a) && isNum(b)) return nval(a) === nval(b);
    if (typeof a === 'boolean' && isNum(b)) return (a ? 1 : 0) === nval(b);
    if (typeof b === 'boolean' && isNum(a)) return (b ? 1 : 0) === nval(a);
    if (a === null || b === null) return false;
    if (Array.isArray(a) && Array.isArray(b)) {
      if (a.length !== b.length) return false;
      for (var i = 0; i < a.length; i++) if (!looseEq(a[i], b[i])) return false;
      return true;
    }
    if (a instanceof IDict && b instanceof IDict) {
      if (a.map.size !== b.map.size) return false;
      var ok = true;
      a.map.forEach(function (pair, k) { if (!b.map.has(k) || !looseEq(pair[1], b.get(pair[0]))) ok = false; });
      return ok;
    }
    return false;
  }

  // ---------- 表达式 ----------
  Interp.prototype.eval = function (n, env) {
    if (!n) return null;
    this.tick();
    switch (n.k) {
      case 'Num': return n.f ? new Float(n.v) : n.v;
      case 'Bool': return n.v;
      case 'Null': return null;
      case 'Str': return this.evalStr(n, env);
      case 'Var': return env.get(n.name);
      case 'ArrayLit': {
        var arr = [];
        for (var i = 0; i < n.items.length; i++) arr.push(this.eval(n.items[i], env));
        return arr;
      }
      case 'DictLit': {
        var d = new IDict();
        for (var j = 0; j < n.pairs.length; j++) d.set(this.eval(n.pairs[j].key, env), this.eval(n.pairs[j].value, env));
        return d;
      }
      case 'Tuple': {
        var t = [];
        for (var q = 0; q < n.items.length; q++) t.push(this.eval(n.items[q], env));
        return t;
      }
      case 'Unary': return this.unop(n.op, this.eval(n.expr, env), n);
      case 'Binary': {
        if (n.op === 'and' || n.op === '&&') {
          var l = this.eval(n.left, env);
          return truthy(l) ? this.eval(n.right, env) : l;
        }
        if (n.op === 'or' || n.op === '||') {
          var l2 = this.eval(n.left, env);
          return truthy(l2) ? l2 : this.eval(n.right, env);
        }
        var a = this.eval(n.left, env);
        var b = this.eval(n.right, env);
        return this.binop(n.op, a, b, n);
      }
      case 'Ternary': return truthy(this.eval(n.cond, env)) ? this.eval(n.a, env) : this.eval(n.b, env);
      case 'Attr': {
        var o = this.eval(n.obj, env);
        return this.getProp(o, n.name, n);
      }
      case 'Index': {
        var oi = this.eval(n.obj, env);
        var idx = this.eval(n.index, env);
        return this.getIndex(oi, idx, n);
      }
      case 'Slice': {
        var os = this.eval(n.obj, env);
        var st = n.start ? this.eval(n.start, env) : null;
        var en = n.end ? this.eval(n.end, env) : null;
        var sp = n.step ? this.eval(n.step, env) : null;
        return this.sliceOf(os, st, en, sp, n);
      }
      case 'Call': {
        var callee = this.eval(n.callee, env);
        var args = [];
        for (var k = 0; k < n.args.length; k++) args.push(this.eval(n.args[k], env));
        return this.callValue(callee, args, n, env);
      }
      case 'New': {
        var cls = this.eval(n.cls, env);
        if (!(cls instanceof IClass)) throw ImporError('TypeError', 'new 的目标不是类型：' + toStr(cls));
        var args2 = [];
        for (var m = 0; m < n.args.length; m++) args2.push(this.eval(n.args[m], env));
        return this.instantiate(cls, args2, n);
      }
      case 'Assign': {
        var val2;
        if (n.op === '=') val2 = this.eval(n.value, env);
        else {
          var cur2 = this.readTarget(n.target, env);
          val2 = this.binop(n.op.charAt(0), cur2, this.eval(n.value, env));
        }
        var old2 = n.postfix ? this.readTarget(n.target, env) : val2;
        this.assignTo(n.target, val2, env, n.scope);
        return n.postfix ? old2 : val2;
      }
      case 'Lambda': {
        return new IFunc('<lambda>', n.params, n.body, env, this.curClass);
      }
      case 'Super': {
        var self = env.get('self');
        if (!self || !self.cls) throw ImporError('RuntimeError', 'super 只能在类方法中使用');
        return { __super: true, self: self, cls: self.cls };
      }
      default:
        throw ImporError('RuntimeError', '未知表达式类型：' + n.k);
    }
  };

  Interp.prototype.evalStr = function (n, env) {
    var s = '';
    for (var i = 0; i < n.parts.length; i++) {
      var p = n.parts[i];
      if (p.s !== undefined) s += p.s;
      else s += toStr(this.eval(p.e, env));
    }
    return s;
  };

  Interp.prototype.unop = function (op, v, node) {
    if (op === 'not') return !truthy(v);
    if (op === '-') {
      if (isFloat(v)) return new Float(-v.v);
      if (typeof v === 'number') return -v;
      if (typeof v === 'boolean') return -(v ? 1 : 0);
      throw ImporError('TypeError', '一元 - 不能作用于 ' + typeName(v));
    }
    if (op === '+') {
      if (typeof v === 'boolean') return v ? 1 : 0;
      return v;
    }
    throw ImporError('RuntimeError', '未知一元运算符：' + op);
  };

  Interp.prototype.binop = function (op, a, b, node) {
    switch (op) {
      case '+': {
        if (typeof a === 'string' || typeof b === 'string') {
          if (typeof a === 'string' && typeof b === 'string') return a + b;
          throw ImporError('TypeError', '不能把 ' + typeName(a) + ' 和 ' + typeName(b) + ' 相加');
        }
        if (Array.isArray(a) && Array.isArray(b)) return a.concat(b);
        return this.numOp(op, a, b);
      }
      case '-': case '*': case '/': case '%': case '**':
        if (op === '*' && typeof a === 'string' && typeof b === 'number') {
          var n = Math.max(0, Math.floor(b));
          return a.repeat(n);
        }
        if (op === '*' && typeof b === 'string' && typeof a === 'number') {
          var n2 = Math.max(0, Math.floor(a));
          return b.repeat(n2);
        }
        return this.numOp(op, a, b);
      case '..': {
        var lo = Math.floor(nval(a)), hi = Math.floor(nval(b));
        var out = [];
        for (var i = lo; i <= hi; i++) out.push(i);
        return out;
      }
      case '==': return looseEq(a, b);
      case '!=': case '<>': return !looseEq(a, b);
      case '<': case '<=': case '>': case '>=': return this.compare(op, a, b);
      default:
        throw ImporError('RuntimeError', '未知运算符：' + op);
    }
  };

  Interp.prototype.numOp = function (op, a, b) {
    if (!isNum(a) || !isNum(b)) {
      throw ImporError('TypeError', '运算符 ' + op + ' 不支持 ' + typeName(a) + ' 和 ' + typeName(b));
    }
    var x = nval(a), y = nval(b);
    var anyF = isFloat(a) || isFloat(b);
    if (op === '+') return anyF ? new Float(x + y) : x + y;
    if (op === '-') return anyF ? new Float(x - y) : x - y;
    if (op === '*') return anyF ? new Float(x * y) : x * y;
    if (op === '/') {
      if (y === 0) throw ImporError('ZeroDivisionError', '除以零');
      return new Float(x / y);
    }
    if (op === '%') {
      if (y === 0) throw ImporError('ZeroDivisionError', '对零取模');
      var r = x % y;
      if (r !== 0 && (r < 0) !== (y < 0)) r += y;
      return anyF ? new Float(r) : r;
    }
    if (op === '**') {
      var p = Math.pow(x, y);
      if (anyF) return new Float(p);
      return Number.isInteger(p) ? p : new Float(p);
    }
    throw ImporError('RuntimeError', '未知运算符：' + op);
  };

  Interp.prototype.compare = function (op, a, b) {
    var x, y;
    var bothNum = isNum(a) && isNum(b);
    if (bothNum) { x = nval(a); y = nval(b); }
    else if (typeof a === 'string' && typeof b === 'string') { x = a; y = b; }
    else if (typeof a === 'boolean' && typeof b === 'boolean') { x = a ? 1 : 0; y = b ? 1 : 0; }
    else {
      throw ImporError('TypeError', '不能比较 ' + typeName(a) + ' 和 ' + typeName(b));
    }
    if (op === '<') return x < y;
    if (op === '<=') return x <= y;
    if (op === '>') return x > y;
    if (op === '>=') return x >= y;
    throw ImporError('RuntimeError', '未知比较运算符：' + op);
  };

  Interp.prototype.getProp = function (o, name, node) {
    if (o === null || o === undefined) throw ImporError('AttributeError', "'none' 没有属性 " + name);
    if (o instanceof Error || o.imporName) {
      if (name === 'msg' || name === 'message') return o.msg || o.message || '';
      if (name === 'cause') return o.cause === undefined ? null : o.cause;
      if (name === 'stack') return o.stack || [];
      if (name === 'type' || name === 'name') return o.imporName || 'Error';
      if (name === 'line') return (o.stack && o.stack.length) ? o.stack[o.stack.length - 1].line : 0;
    }
    if (o.__super) {
      var sup = o.cls.superClass;
      if (!sup) throw ImporError('AttributeError', '没有父类');
      var m = sup.findMethod(name);
      if (!m) throw ImporError('AttributeError', '父类没有方法 ' + name);
      return new Bound(m, o.self);
    }
    if (o instanceof IInstance) {
      if (o.fields.has(name)) return o.fields.get(name);
      var mm = o.cls.findMethod(name);
      if (mm) return new Bound(mm, o);
      throw ImporError('AttributeError', '实例没有属性 ' + name);
    }
    if (o instanceof IModule) {
      if (o.props.has(name)) return o.props.get(name);
      throw ImporError('AttributeError', '模块 ' + o.name + ' 没有 ' + name);
    }
    if (o instanceof IEnum) {
      if (o.members.has(name)) return o.members.get(name);
      throw ImporError('AttributeError', '枚举 ' + o.name + ' 没有 ' + name);
    }
    if (o instanceof IDict) {
      var methods = {
        keys: function () { return o.keys(); },
        values: function () { return o.vals(); },
        items: function () { var r = []; o.map.forEach(function (p) { r.push([p[0], p[1]]); }); return r; },
        get: function (args) { return o.has(args[0]) ? o.get(args[0]) : (args.length > 1 ? args[1] : null); },
        has: function (args) { return o.has(args[0]); },
        contains: function (args) { return o.has(args[0]); }
      };
      if (methods[name]) return new Native(name, function (args) { return methods[name](args); });
    }
    if (typeof o === 'string') {
      if (name === 'length') return chars(o).length;
    }
    if (Array.isArray(o)) {
      if (name === 'length') return o.length;
    }
    if (typeof o === 'object' && Object.prototype.hasOwnProperty.call(o, name)) return o[name];
    throw ImporError('AttributeError', typeName(o) + ' 没有属性 ' + name);
  };

  Interp.prototype.getIndex = function (o, idx, node) {
    if (typeof o === 'string') {
      var cs = chars(o);
      var i = this.toIndex(idx, cs.length, '字符串');
      if (i < 0 || i >= cs.length) throw ImporError('IndexError', '字符串下标越界：' + idx + '（长度 ' + cs.length + '）');
      return cs[i];
    }
    if (Array.isArray(o)) {
      var k = this.toIndex(idx, o.length, '数组');
      if (k < 0 || k >= o.length) throw ImporError('IndexError', '数组下标越界：' + idx + '（长度 ' + o.length + '）');
      return o[k];
    }
    if (o instanceof IDict) {
      if (!o.has(idx)) throw ImporError('KeyError', '字典中没有键：' + toStr(idx));
      return o.get(idx);
    }
    throw ImporError('TypeError', typeName(o) + ' 不支持下标访问');
  };

  Interp.prototype.toIndex = function (idx, len, what) {
    if (!isNum(idx)) throw ImporError('TypeError', what + '下标必须是整数');
    var i = Math.trunc(nval(idx));
    if (i < 0) i += len;
    return i;
  };

  Interp.prototype.sliceOf = function (o, start, end, step, node) {
    var seq;
    if (typeof o === 'string') seq = chars(o);
    else if (Array.isArray(o)) seq = o;
    else throw ImporError('TypeError', typeName(o) + ' 不支持切片');
    var len = seq.length;
    var sp = step === null || step === undefined ? 1 : Math.trunc(nval(step));
    if (sp === 0) throw ImporError('ValueError', '切片步长不能为 0');
    var lo = 0, hi = len;
    if (sp > 0) {
      lo = start === null || start === undefined ? 0 : this.toIndex(start, len, '切片');
      hi = end === null || end === undefined ? len : this.toIndex(end, len, '切片');
      lo = Math.max(0, Math.min(len, lo));
      hi = Math.max(0, Math.min(len, hi));
      var out = [];
      for (var i = lo; i < hi; i += sp) out.push(seq[i]);
      return typeof o === 'string' ? out.join('') : out;
    }
    lo = start === null || start === undefined ? len - 1 : this.toIndex(start, len, '切片');
    hi = end === null || end === undefined ? -1 : this.toIndex(end, len, '切片');
    var out2 = [];
    for (var j = lo; j > hi; j += sp) {
      if (j >= 0 && j < len) out2.push(seq[j]);
    }
    return typeof o === 'string' ? out2.join('') : out2;
  };

  Interp.prototype.readTarget = function (t, env) {
    if (t.k === 'Var') return env.get(t.name);
    if (t.k === 'Attr') return this.getProp(this.eval(t.obj, env), t.name);
    if (t.k === 'Index') return this.getIndex(this.eval(t.obj, env), this.eval(t.index, env));
    throw ImporError('RuntimeError', '无法作为赋值目标');
  };

  Interp.prototype.assignTo = function (t, v, env, scope) {
    if (t.k === 'Var') {
      if (scope === 'global') this.globals.set(t.name, v);
      else if (scope === 'nonlocal') env.set(t.name, v);
      else env.set(t.name, v);
      return;
    }
    if (t.k === 'Attr') {
      var o = this.eval(t.obj, env);
      if (o instanceof IInstance) { o.fields.set(t.name, v); return; }
      if (o instanceof IModule) { o.props.set(t.name, v); return; }
      if (o instanceof IDict) { o.set(t.name, v); return; }
      throw ImporError('AttributeError', '不能给 ' + typeName(o) + ' 的属性赋值');
    }
    if (t.k === 'Index') {
      var o2 = this.eval(t.obj, env);
      var idx = this.eval(t.index, env);
      if (Array.isArray(o2)) {
        var i = this.toIndex(idx, o2.length, '数组');
        if (i < 0 || i >= o2.length) throw ImporError('IndexError', '数组下标越界：' + idx);
        o2[i] = v;
        return;
      }
      if (o2 instanceof IDict) { o2.set(idx, v); return; }
      if (typeof o2 === 'string') throw ImporError('TypeError', '字符串不可修改');
      throw ImporError('TypeError', typeName(o2) + ' 不支持下标赋值');
    }
    throw ImporError('RuntimeError', '无法赋值');
  };

  Interp.prototype.instantiate = function (cls, args, node) {
    var inst = new IInstance(cls);
    var fields = cls.collectFields();
    for (var i = 0; i < fields.length; i++) {
      var fv = fields[i].init;
      inst.fields.set(fields[i].name, typeof fv === 'function' ? fv() : fv);
    }
    for (var k = 0; k < fields.length && k < args.length; k++) inst.fields.set(fields[k].name, args[k]);
    var ctor = cls.findMethod('__init__') || cls.findMethod('init') || cls.findMethod(cls.name);
    if (ctor) this.invoke(ctor, inst, args, node);
    return inst;
  };

  Interp.prototype.iterItems = function (it) {
    if (Array.isArray(it)) return it.slice();
    if (typeof it === 'string') return chars(it);
    if (it instanceof IDict) return it.keys();
    if (it instanceof IEnum) { var a = []; it.members.forEach(function (v) { a.push(v); }); return a; }
    throw ImporError('TypeError', typeName(it) + ' 不可迭代');
  };

  Interp.prototype.callValue = function (fn, args, node, env) {
    if (fn instanceof Bound) return this.invoke(fn.fn, fn.self, args, node);
    if (fn instanceof IFunc) return this.invoke(fn, null, args, node);
    if (fn instanceof Native) return fn.nativeFn(args, this, node);
    if (fn && fn.__excType) {
      var msg = args.length ? toStr(args[0]) : fn.name;
      var e = ImporError(fn.name, msg, args.length > 1 ? args[1] : null);
      e.__madeExc = true;
      e.__excObj = true;
      return e;
    }
    if (fn instanceof IClass) return this.instantiate(fn, args, node);
    throw ImporError('TypeError', '值 ' + toStr(fn) + ' 不可调用');
  };

  Interp.prototype.invoke = function (fn, self, args, node) {
    if (this.depth >= this.maxDepth) throw ImporError('RecursionError', '递归过深（超过 ' + this.maxDepth + ' 层）');
    this.depth++;
    var env = new Env(fn.closure || this.globals);
    for (var i = 0; i < fn.params.length; i++) env.declare(fn.params[i], i < args.length ? args[i] : null);
    if (self) env.declare('self', self);
    var ctx = { defers: [] };
    this.ctxStack.push(ctx);
    var line = node && node.line ? node.line : 0;
    this.frames.push({ name: fn.name || '<lambda>', line: line });
    try {
      var r = this.execBlock(fn.body, env);
      return r.expr ? r.v : null;
    } catch (e) {
      if (e instanceof RetSig) return e.v;
      if (e && e.imporName && !e.__excObj) {
        e.stack = this.frames.slice();
      }
      throw e;
    } finally {
      this.runDefers(ctx);
      this.ctxStack.pop();
      this.frames.pop();
      this.depth--;
    }
  };

  // ---------- 模块 ----------
  Interp.prototype.doImport = function (st, env) {
    var mod = this.resolveModule(st.path);
    var rootName = st.alias || st.path[0];
    if (st.alias) { env.declare(st.alias, mod); this.globals.declare(st.alias, mod); }
    else {
      var root = this.stdRoot();
      env.set(st.path[0], root);
      this.globals.set(st.path[0], root);
    }
    return null;
  };

  Interp.prototype.doFromImport = function (st, env) {
    var mod = this.resolveModule(st.path);
    for (var i = 0; i < st.names.length; i++) {
      var spec = st.names[i];
      if (spec === '*') {
        mod.props.forEach(function (v, k) { env.set(k, v); });
        continue;
      }
      var parts = spec.split(' as ');
      var name = parts[0].trim();
      var alias = parts[1] ? parts[1].trim() : name;
      if (!mod.props.has(name)) throw ImporError('ImportError', '模块 ' + st.path.join('.') + ' 没有 ' + name);
      env.set(alias, mod.props.get(name));
    }
    return null;
  };

  Interp.prototype.doUse = function (st, env) {
    var mod = this.resolveModule(st.path);
    mod.props.forEach(function (v, k) { env.set(k, v); });
    return null;
  };

  Interp.prototype.stdRoot = function () { return this.std; };

  Interp.prototype.resolveModule = function (path) {
    if (path[0] !== 'std') throw ImporError('ImportError', '浏览器版只支持内置 std 模块，无法导入：' + path.join('.'));
    var cur = this.std;
    for (var i = 1; i < path.length; i++) {
      if (!(cur instanceof IModule) || !cur.props.has(path[i])) {
        throw ImporError('ImportError', '找不到模块：' + path.join('.'));
      }
      cur = cur.props.get(path[i]);
    }
    return cur;
  };

  // ============ 内建函数 ============
  function reg(target, name, fn) { target.props.set(name, new Native(name, fn)); }

  function installTypes(it) {
    var names = ['Exception', 'ValueError', 'TypeError', 'NameError', 'IndexError', 'KeyError',
      'ZeroDivisionError', 'AssertionError', 'AttributeError', 'RuntimeError', 'RecursionError',
      'ImportError', 'TimeoutError', 'OverflowError', 'OSError', 'ArithmeticError', 'SecurityError'];
    for (var i = 0; i < names.length; i++) {
      var t = { __excType: true, name: names[i] };
      it.excTypes.set(names[i], t);
      it.globals.declare(names[i], t);
    }
  }

  function installBuiltins(it) {
    var g = it.globals;

    function def(name, fn) { g.declare(name, new Native(name, fn)); }

    def('print', function (args) {
      it.out.push(args.map(toStr).join(' ') + '\n');
      return null;
    });
    def('println', function (args) {
      it.out.push(args.map(toStr).join(' ') + '\n');
      return null;
    });
    def('to_str', function (args) { return toStr(args[0]); });
    def('str', function (args) { return args.length ? toStr(args[0]) : ''; });
    def('int', function (args) {
      var v = args[0];
      if (isNum(v)) return Math.trunc(nval(v));
      if (typeof v === 'string') {
        var n = parseInt(v.trim(), 10);
        if (isNaN(n)) throw ImporError('ValueError', "无法转换为整数：'" + v + "'");
        return n;
      }
      if (typeof v === 'boolean') return v ? 1 : 0;
      throw ImporError('TypeError', 'int() 不支持 ' + typeName(v));
    });
    def('float', function (args) {
      var v = args[0];
      if (isNum(v)) return new Float(nval(v));
      if (typeof v === 'string') {
        var n = parseFloat(v.trim());
        if (isNaN(n)) throw ImporError('ValueError', "无法转换为浮点数：'" + v + "'");
        return new Float(n);
      }
      throw ImporError('TypeError', 'float() 不支持 ' + typeName(v));
    });
    def('bool', function (args) { return truthy(args[0]); });
    def('type', function (args) { return typeName(args[0]); });
    def('type_of', function (args) { return typeName(args[0]); });
    def('len', function (args) {
      var v = args[0];
      if (typeof v === 'string') return chars(v).length;
      if (Array.isArray(v)) return v.length;
      if (v instanceof IDict) return v.map.size;
      throw ImporError('TypeError', 'len() 不支持 ' + typeName(v));
    });
    def('range', function (args) {
      var out = [];
      var a = 0, b = 0, step = 1;
      if (args.length === 1) { b = Math.trunc(nval(args[0])); }
      else { a = Math.trunc(nval(args[0])); b = Math.trunc(nval(args[1])); if (args.length > 2) step = Math.trunc(nval(args[2])); }
      if (step === 0) throw ImporError('ValueError', 'range 步长不能为 0');
      if (step > 0) for (var i = a; i < b; i += step) out.push(i);
      else for (var j = a; j > b; j += step) out.push(j);
      return out;
    });
    def('abs', function (args) {
      var v = args[0];
      if (isFloat(v)) return new Float(Math.abs(v.v));
      if (typeof v === 'number') return Math.abs(v);
      throw ImporError('TypeError', 'abs() 不支持 ' + typeName(v));
    });
    def('min', function (args) {
      var arr = args.length === 1 && Array.isArray(args[0]) ? args[0] : args;
      if (!arr.length) throw ImporError('ValueError', 'min() 需要至少一个值');
      var m = arr[0];
      for (var i = 1; i < arr.length; i++) if (nval(arr[i]) < nval(m)) m = arr[i];
      return m;
    });
    def('max', function (args) {
      var arr = args.length === 1 && Array.isArray(args[0]) ? args[0] : args;
      if (!arr.length) throw ImporError('ValueError', 'max() 需要至少一个值');
      var m = arr[0];
      for (var i = 1; i < arr.length; i++) if (nval(arr[i]) > nval(m)) m = arr[i];
      return m;
    });
    def('sum', function (args) {
      var arr = Array.isArray(args[0]) ? args[0] : args;
      var s = 0, f = false;
      for (var i = 0; i < arr.length; i++) { if (isFloat(arr[i])) f = true; s += nval(arr[i]); }
      return f ? new Float(s) : s;
    });
    def('div', function (args) {
      var a = Math.trunc(nval(args[0])), b = Math.trunc(nval(args[1]));
      if (b === 0) throw ImporError('ZeroDivisionError', '除以零');
      var q = Math.floor(a / b);
      return q;
    });
    def('round', function (args) {
      var v = nval(args[0]);
      var d = args.length > 1 ? nval(args[1]) : 0;
      var f = Math.pow(10, d);
      var r = Math.round(v * f) / f;
      return d === 0 ? r : new Float(r);
    });
    def('floor', function (args) { return Math.floor(nval(args[0])); });
    def('ceil', function (args) { return Math.ceil(nval(args[0])); });
    def('sqrt', function (args) {
      var v = nval(args[0]);
      if (v < 0) throw ImporError('ValueError', '负数不能开平方');
      return new Float(Math.sqrt(v));
    });
    def('pow', function (args) { return it.numOp('**', args[0], args[1]); });
    def('strcut', function (args) {
      var s = String(args[0]);
      var cs = chars(s);
      var a = args.length > 1 ? Math.trunc(nval(args[1])) : 0;
      var b = args.length > 2 ? Math.trunc(nval(args[2])) : cs.length;
      if (a < 0) a += cs.length;
      if (b < 0) b += cs.length;
      return cs.slice(Math.max(0, a), Math.max(0, b)).join('');
    });
    def('arrfill', function (args) {
      var n = Math.trunc(nval(args[0]));
      var v = args.length > 1 ? args[1] : 0;
      var out = [];
      for (var i = 0; i < n; i++) out.push(v);
      return out;
    });
    def('expect', function (args) {
      if (!truthy(args[0])) throw ImporError('AssertionError', args.length > 1 ? toStr(args[1]) : 'expect 失败');
      return args[0];
    });
    def('input', function (args) {
      if (it.inputProvider) return it.inputProvider(args.length ? toStr(args[0]) : '');
      throw ImporError('RuntimeError', '浏览器环境不支持交互式 input()，请在源码里写死输入值');
    });
    def('exit', function (args) { throw new ExitSig(args.length ? Math.trunc(nval(args[0])) : 0); });
    def('mem', function () { return 0; });
    def('gc', function () { return 0; });
    def('autogc', function (args) { return args[0]; });
    def('chr', function (args) { return String.fromCodePoint(Math.trunc(nval(args[0]))); });
    def('ord', function (args) { return String(args[0]).codePointAt(0); });
    def('hex', function (args) { return '0x' + Math.trunc(nval(args[0])).toString(16); });
    def('bin', function (args) { return '0b' + Math.trunc(nval(args[0])).toString(2); });
    def('oct', function (args) { return '0o' + Math.trunc(nval(args[0])).toString(8); });
    def('clamp', function (args) {
      var v = nval(args[0]), lo = nval(args[1]), hi = nval(args[2]);
      return isFloat(args[0]) ? new Float(Math.min(hi, Math.max(lo, v))) : Math.min(hi, Math.max(lo, v));
    });

    // 字符串 / 列表通用
    def('upper', function (args) { return String(args[0]).toUpperCase(); });
    def('lower', function (args) { return String(args[0]).toLowerCase(); });
    def('trim', function (args) { return String(args[0]).trim(); });
    def('split', function (args) {
      var s = String(args[0]);
      var sep = args.length > 1 ? String(args[1]) : null;
      return sep === null ? Array.from(s.trim() === '' ? [] : s.trim().split(/\s+/)) : s.split(sep);
    });
    def('join', function (args) {
      var arr = Array.isArray(args[0]) ? args[0] : args;
      var sep = args.length > 1 ? String(args[1]) : '';
      return arr.map(toStr).join(sep);
    });
    def('replace', function (args) { return String(args[0]).split(String(args[1])).join(String(args[2])); });
    def('startswith', function (args) { return String(args[0]).startsWith(String(args[1])); });
    def('endswith', function (args) { return String(args[0]).endsWith(String(args[1])); });
    def('contains', function (args) {
      var c = args[0];
      if (typeof c === 'string') return c.indexOf(String(args[1])) >= 0;
      if (Array.isArray(c)) { for (var i = 0; i < c.length; i++) if (looseEq(c[i], args[1])) return true; return false; }
      if (c instanceof IDict) return c.has(args[1]);
      throw ImporError('TypeError', 'contains 不支持 ' + typeName(c));
    });
    def('index_of', function (args) {
      var c = args[0];
      if (typeof c === 'string') return chars(c).indexOf(args[1]);
      if (Array.isArray(c)) { for (var i = 0; i < c.length; i++) if (looseEq(c[i], args[1])) return i; return -1; }
      throw ImporError('TypeError', 'index_of 不支持 ' + typeName(c));
    });
    def('push', function (args) { if (!Array.isArray(args[0])) throw ImporError('TypeError', 'push 需要数组'); args[0].push(args[1]); return args[0].length; });
    def('pop', function (args) {
      if (!Array.isArray(args[0])) throw ImporError('TypeError', 'pop 需要数组');
      if (args.length > 1) return args[0].splice(Math.trunc(nval(args[1])), 1)[0];
      return args[0].pop();
    });
    def('slice', function (args) {
      var seq = args[0];
      var a = args.length > 1 ? Math.trunc(nval(args[1])) : 0;
      var b = args.length > 2 ? Math.trunc(nval(args[2])) : (typeof seq === 'string' ? chars(seq).length : seq.length);
      if (typeof seq === 'string') return chars(seq).slice(a, b).join('');
      return seq.slice(a, b);
    });
    def('sort', function (args) {
      var arr = args[0];
      if (!Array.isArray(arr)) throw ImporError('TypeError', 'sort 需要数组');
      arr.sort(function (x, y) { return nval(x) < nval(y) ? -1 : (nval(x) > nval(y) ? 1 : 0); });
      return arr;
    });
    def('reverse', function (args) {
      var v = args[0];
      if (typeof v === 'string') return chars(v).reverse().join('');
      if (Array.isArray(v)) return v.slice().reverse();
      throw ImporError('TypeError', 'reverse 不支持 ' + typeName(v));
    });
    def('keys', function (args) { return args[0].keys(); });
    def('values', function (args) { return args[0].vals(); });
    def('items', function (args) { var r = []; args[0].map.forEach(function (p) { r.push([p[0], p[1]]); }); return r; });
    def('get', function (args) { return args[0].has(args[1]) ? args[0].get(args[1]) : (args.length > 2 ? args[2] : null); });
    def('has', function (args) { return args[0].has(args[1]); });

    // JSON
    def('json_encode', function (args) { return JSON.stringify(toPlain(args[0])); });
    def('json_decode', function (args) { return fromPlain(JSON.parse(String(args[0]))); });
    def('json_parse', function (args) { return fromPlain(JSON.parse(String(args[0]))); });
    def('json_stringify', function (args) { return JSON.stringify(toPlain(args[0])); });

    // 图形/向量占位
    def('vec2', function (args) {
      var inst = new IInstance(it.classes.get('Vec2') || makeVecClass(it));
      inst.fields.set('x', args.length ? args[0] : 0);
      inst.fields.set('y', args.length > 1 ? args[1] : 0);
      return inst;
    });
    def('rgb', function (args) {
      var d = new IDict();
      d.set('r', args[0] || 0); d.set('g', args[1] || 0); d.set('b', args[2] || 0);
      return d;
    });
    // 官方内建清单里的别名
    def('sum_arr', function (a) { return it.callValue(it.globals.get('sum'), [a[0]]); });
    def('arrappend', function (a) { return it.callValue(it.globals.get('push'), a); });
    def('arrayappend', function (a) { return it.callValue(it.globals.get('push'), a); });
    def('strjoin', function (a) { return (Array.isArray(a[0]) ? a[0] : a).map(toStr).join(a.length > 1 ? String(a[1]) : ''); });
    def('strfind', function (a) { return it.callValue(it.globals.get('index_of'), a); });
    def('strpad', function (a) {
      var s = String(a[0]), n = Math.trunc(nval(a[1]));
      var p = a.length > 2 ? String(a[2]).charAt(0) || ' ' : ' ';
      while (chars(s).length < n) s = s + p;
      return s;
    });
    def('randi', function (a) {
      var lo = a.length > 1 ? Math.trunc(nval(a[0])) : 0;
      var hi = a.length > 1 ? Math.trunc(nval(a[1])) : Math.trunc(nval(a[0]));
      return lo + Math.floor(Math.random() * (hi - lo + 1));
    });
    def('seed', function () { return null; });
    def('inputstr', function (a) { return it.callValue(it.globals.get('input'), a); });
    def('fileread', function () { throw ImporError('OSError', '浏览器环境不能读取本地文件'); });
    def('filewrite', function () { throw ImporError('OSError', '浏览器环境不能写入本地文件'); });

    def('now', function () { return new Float(Date.now() / 1000); });
    def('clock', function () { return new Float((Date.now() - it.startTime) / 1000); });
    def('sleep', function () { return null; });
  }

  function makeVecClass(it) {
    var cls = new IClass('Vec2', null);
    cls.fields = [{ name: 'x', init: 0 }, { name: 'y', init: 0 }];
    var lenFn = new Native('length', function (args, interp, node) {
      var self = args.__self;
      return new Float(Math.sqrt(self.fields.get('x') * self.fields.get('x') + self.fields.get('y') * self.fields.get('y')));
    });
    cls.methods.set('length', lenFn);
    it.classes.set('Vec2', cls);
    return cls;
  }

  function toPlain(v) {
    if (v === null || v === undefined) return null;
    if (isFloat(v)) return v.v;
    if (typeof v === 'boolean' || typeof v === 'number' || typeof v === 'string') return v;
    if (Array.isArray(v)) return v.map(toPlain);
    if (v instanceof IDict) {
      var o = {};
      v.map.forEach(function (p) { o[typeof p[0] === 'string' ? p[0] : toStr(p[0])] = toPlain(p[1]); });
      return o;
    }
    if (v instanceof IInstance) {
      var o2 = {};
      v.fields.forEach(function (val, k) { o2[k] = toPlain(val); });
      return o2;
    }
    return toStr(v);
  }

  function fromPlain(v) {
    if (v === null || v === undefined) return null;
    if (typeof v === 'number') return Number.isInteger(v) ? v : new Float(v);
    if (typeof v === 'string' || typeof v === 'boolean') return v;
    if (Array.isArray(v)) return v.map(fromPlain);
    if (typeof v === 'object') {
      var d = new IDict();
      Object.keys(v).forEach(function (k) { d.set(k, fromPlain(v[k])); });
      return d;
    }
    return null;
  }

  // ============ std 模块 ============
  function installStd(it) {
    var std = new IModule('std');

    function sub(parent, name) { var m = new IModule(name); parent.props.set(name, m); return m; }

    var text = sub(std, 'text');
    reg(text, 'len', function (a) { return it.callValue(it.globals.get('len'), a); });
    reg(text, 'upper', function (a) { return String(a[0]).toUpperCase(); });
    reg(text, 'lower', function (a) { return String(a[0]).toLowerCase(); });
    reg(text, 'trim', function (a) { return String(a[0]).trim(); });
    reg(text, 'split', function (a) {
      var s = String(a[0]);
      if (a.length < 2) return Array.from(s);
      return s.split(String(a[1]));
    });
    reg(text, 'join', function (a) {
      var arr = Array.isArray(a[0]) ? a[0] : a;
      return arr.map(toStr).join(a.length > 1 ? String(a[1]) : '');
    });
    reg(text, 'replace', function (a) { return String(a[0]).split(String(a[1])).join(String(a[2])); });
    reg(text, 'contains', function (a) { return String(a[0]).indexOf(String(a[1])) >= 0; });
    reg(text, 'startswith', function (a) { return String(a[0]).startsWith(String(a[1])); });
    reg(text, 'endswith', function (a) { return String(a[0]).endsWith(String(a[1])); });
    reg(text, 'slice', function (a) { return it.callValue(it.globals.get('strcut'), a); });
    reg(text, 'repeat', function (a) { return String(a[0]).repeat(Math.max(0, Math.trunc(nval(a[1])))); });
    reg(text, 'reverse', function (a) { return chars(String(a[0])).reverse().join(''); });
    reg(text, 'index_of', function (a) { return chars(String(a[0])).indexOf(String(a[1])); });

    var math = sub(std, 'math');
    var bindMath = function (name, native) { reg(math, name, function (a) { return it.callValue(it.globals.get(native), a); }); };
    bindMath('abs', 'abs'); bindMath('sqrt', 'sqrt'); bindMath('floor', 'floor');
    bindMath('ceil', 'ceil'); bindMath('round', 'round'); bindMath('pow', 'pow');
    bindMath('min', 'min'); bindMath('max', 'max');
    reg(math, 'pi', function () { return new Float(Math.PI); });
    reg(math, 'e', function () { return new Float(Math.E); });
    reg(math, 'sin', function (a) { return new Float(Math.sin(nval(a[0]))); });
    reg(math, 'cos', function (a) { return new Float(Math.cos(nval(a[0]))); });
    reg(math, 'tan', function (a) { return new Float(Math.tan(nval(a[0]))); });
    reg(math, 'log', function (a) { return new Float(Math.log(nval(a[0]))); });
    reg(math, 'log10', function (a) { return new Float(Math.log10(nval(a[0]))); });
    reg(math, 'random', function () { return new Float(Math.random()); });
    reg(math, 'randint', function (a) {
      var lo = Math.trunc(nval(a[0])), hi = Math.trunc(nval(a[1]));
      return lo + Math.floor(Math.random() * (hi - lo + 1));
    });
    reg(math, 'is_even', function (a) { return Math.trunc(nval(a[0])) % 2 === 0; });
    reg(math, 'is_odd', function (a) { return Math.floor(Math.trunc(nval(a[0])) % 2) !== 0; });

    var list = sub(std, 'list');
    reg(list, 'len', function (a) { return a[0].length; });
    reg(list, 'push', function (a) { a[0].push(a[1]); return a[0].length; });
    reg(list, 'pop', function (a) { return a[0].pop(); });
    reg(list, 'sort', function (a) { return it.callValue(it.globals.get('sort'), a); });
    reg(list, 'reverse', function (a) { return a[0].slice().reverse(); });
    reg(list, 'contains', function (a) { return it.callValue(it.globals.get('contains'), a); });
    reg(list, 'slice', function (a) { return it.callValue(it.globals.get('slice'), a); });
    reg(list, 'sum', function (a) { return it.callValue(it.globals.get('sum'), a); });

    var dict = sub(std, 'dict');
    reg(dict, 'keys', function (a) { return a[0].keys(); });
    reg(dict, 'values', function (a) { return a[0].vals(); });
    reg(dict, 'items', function (a) { var r = []; a[0].map.forEach(function (p) { r.push([p[0], p[1]]); }); return r; });
    reg(dict, 'get', function (a) { return a[0].has(a[1]) ? a[0].get(a[1]) : (a.length > 2 ? a[2] : null); });
    reg(dict, 'set', function (a) { a[0].set(a[1], a[2]); return null; });
    reg(dict, 'has', function (a) { return a[0].has(a[1]); });

    var json = sub(std, 'json');
    reg(json, 'encode', function (a) { return JSON.stringify(toPlain(a[0])); });
    reg(json, 'decode', function (a) { return fromPlain(JSON.parse(String(a[0]))); });

    var io = sub(std, 'io');
    reg(io, 'print', function (a) { it.out.push(a.map(toStr).join(' ')); return null; });
    reg(io, 'readfile', function () { throw ImporError('OSError', '浏览器环境不能读取本地文件'); });
    reg(io, 'writefile', function () { throw ImporError('OSError', '浏览器环境不能写入本地文件'); });

    var os = sub(std, 'os');
    reg(os, 'exit', function (a) { throw new ExitSig(a.length ? Math.trunc(nval(a[0])) : 0); });
    reg(os, 'time', function () { return new Float(Date.now() / 1000); });

    var random = sub(std, 'random');
    reg(random, 'float', function () { return new Float(Math.random()); });
    reg(random, 'int', function (a) { return Math.trunc(nval(a[0])) + Math.floor(Math.random() * (Math.trunc(nval(a[1])) - Math.trunc(nval(a[0])) + 1)); });
    reg(random, 'choice', function (a) { return a[0][Math.floor(Math.random() * a[0].length)]; });

    var algo = sub(std, 'algo');
    reg(algo, 'sort', function (a) { return it.callValue(it.globals.get('sort'), a); });
    reg(algo, 'reverse', function (a) { return it.callValue(it.globals.get('reverse'), a); });
    reg(algo, 'contains', function (a) { return it.callValue(it.globals.get('contains'), a); });
    reg(algo, 'index_of', function (a) { return it.callValue(it.globals.get('index_of'), a); });
    reg(algo, 'binary_search', function (a) {
      var arr = a[0], target = a[1], lo = 0, hi = arr.length - 1;
      while (lo <= hi) {
        var mid = (lo + hi) >> 1;
        if (arr[mid] === target) return mid;
        if (nval(arr[mid]) < nval(target)) lo = mid + 1; else hi = mid - 1;
      }
      return -1;
    });

    var net = sub(std, 'net');
    reg(net, 'get', function () { throw ImporError('OSError', '浏览器版未开放网络访问'); });
    var sql = sub(std, 'sql');
    reg(sql, 'open', function () { throw ImporError('OSError', '浏览器版未开放数据库访问'); });

    it.std = std;
    it.globals.declare('std', std);
  }

  IM.Interp = Interp;
  IM.IDict = IDict;
  IM.IFunc = IFunc;
  IM.Native = Native;
  IM.toStr = toStr;
  IM.runSource = function (src, opts) {
    var ast = IM.parse(src);
    var it = new Interp(opts);
    return it.run(ast);
  };
})(typeof window !== 'undefined' ? window : globalThis);
