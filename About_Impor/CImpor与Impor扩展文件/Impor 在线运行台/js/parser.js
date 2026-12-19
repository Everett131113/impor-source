/* Impor 浏览器运行台 —— 语法分析层（递归下降 + Pratt 表达式）
 * 产出纯数据 AST，交给 interp.js 求值。
 */
(function (global) {
  'use strict';
  var IM = global.Impor = global.Impor || {};

  var BLOCK_WORDS = ['if', 'unless', 'while', 'for', 'loop', 'func', 'def', 'class', 'struct',
    'enum', 'try', 'match', 'do', 'defer'];

  function ParseError(msg, tok) {
    var e = new SyntaxError(msg);
    e.imporName = 'SyntaxError';
    e.line = tok ? tok.line : 0;
    e.col = tok ? tok.col : 0;
    return e;
  }

  function Parser(tokens, src) {
    this.toks = tokens;
    this.src = src || '';
    this.i = 0;
  }

  Parser.prototype.peek = function (k) { return this.toks[this.i + (k || 0)] || this.toks[this.toks.length - 1]; };
  Parser.prototype.next = function () { return this.toks[this.i++] || this.toks[this.toks.length - 1]; };
  Parser.prototype.isOp = function (v, k) { var t = this.peek(k); return t && t.t === 'op' && t.v === v; };
  Parser.prototype.isName = function (v, k) { var t = this.peek(k); return t && t.t === 'name' && t.v === v; };
  Parser.prototype.isType = function (t, k) { var x = this.peek(k); return x && x.t === t; };
  Parser.prototype.eatOp = function (v) { if (this.isOp(v)) { return this.next(); } return null; };
  Parser.prototype.eatName = function (v) { if (this.isName(v)) { return this.next(); } return null; };
  Parser.prototype.expectOp = function (v) {
    if (!this.isOp(v)) throw ParseError("期望 '" + v + "'，得到 " + this.describe(this.peek()), this.peek());
    return this.next();
  };
  Parser.prototype.describe = function (t) {
    if (!t) return '文件结束';
    if (t.t === 'nl') return '换行';
    if (t.t === 'indent') return '缩进';
    if (t.t === 'dedent') return '减少缩进';
    if (t.t === 'eof') return '文件结束';
    if (t.t === 'str') return '字符串';
    if (t.t === 'num') return '数字';
    return "'" + t.v + "'";
  };
  Parser.prototype.skipSeps = function () {
    while (this.isType('nl') || this.isOp(';')) this.next();
  };
  Parser.prototype.skipNL = function () { while (this.isType('nl')) this.next(); };

  // ---------------- 语句 ----------------
  Parser.prototype.parseProgram = function () {
    var body = [];
    this.skipSeps();
    while (!this.isType('eof')) {
      if (this.isType('dedent')) { this.next(); this.skipSeps(); continue; }
      var st = this.parseStatement();
      if (st) body.push(st);
      this.skipSeps();
    }
    return { k: 'Program', body: body };
  };

  Parser.prototype.parseStatList = function (stop) {
    var body = [];
    this.skipSeps();
    while (true) {
      if (this.isType('eof')) break;
      if (stop === 'dedent' && this.isType('dedent')) break;
      if (stop === '}' && this.isOp('}')) break;
      if (this.isType('indent')) { this.next(); continue; }
      if (this.isType('dedent')) { this.next(); continue; }
      var st = this.parseStatement();
      if (st) body.push(st);
      this.skipSeps();
    }
    return body;
  };

  Parser.prototype.parseSuite = function () {
    if (this.isOp('{')) {
      this.next();
      var body = this.parseStatList('}');
      this.expectOp('}');
      return body;
    }
    if (this.isName('then') || this.isName('则')) { this.next(); }
    if (this.isOp(':')) { this.next(); }
    if (this.isType('nl')) {
      this.next();
      while (this.isType('nl') || this.isOp(';')) this.next();
      if (this.isType('indent')) {
        this.next();
        var b2 = this.parseStatList('dedent');
        if (this.isType('dedent')) this.next();
        return b2;
      }
      return [];
    }
    // quick 单行块
    var one = this.parseStatement();
    return one ? [one] : [];
  };

  Parser.prototype.parseStatement = function () {
    var t = this.peek();
    if (t.t === 'name') {
      switch (t.v) {
        case 'var': case 'const': return this.parseVarDecl(t.v);
        case 'set': return this.parseSet();
        case 'nonlocal': return this.parseScopedSet('nonlocal');
        case 'global': return this.parseScopedSet('global');
        case 'if': case 'unless': return this.parseIf(t.v === 'unless');
        case 'while': return this.parseWhile();
        case 'loop': return this.parseLoop();
        case 'for': return this.parseFor();
        case 'do': return this.parseDo();
        case 'func': case 'def':
          if (this.peek(1) && this.peek(1).t === 'name' && this.looksLikeFuncDecl()) return this.parseFunc();
          break;
        case 'class': if (this.peek(1) && this.peek(1).t === 'name') return this.parseClass(); break;
        case 'struct': if (this.peek(1) && this.peek(1).t === 'name') return this.parseStruct(); break;
        case 'enum': if (this.peek(1) && this.peek(1).t === 'name') return this.parseEnum(); break;
        case 'exception': if (this.peek(1) && this.peek(1).t === 'name') return this.parseException(); break;
        case 'try': return this.parseTry();
        case 'raise': case 'throw': return this.parseRaise();
        case 'return': return this.parseReturn();
        case 'break': this.next(); return { k: 'Break', line: t.line };
        case 'continue': this.next(); return { k: 'Continue', line: t.line };
        case 'match': case 'switch': if (this.matchFollows()) return this.parseMatch(); break;
        case 'import': return this.parseImport();
        case 'from': return this.parseFromImport();
        case 'use': case '用': return this.parseUse();
        case 'export': return this.parseExport();
        case 'defer': if (this.deferFollows()) return this.parseDefer(); break;
        case 'assert': this.next(); return { k: 'Assert', cond: this.parseExpr(), line: t.line };
        case 'print': if (!this.isOp('(', 1)) return this.parseBarePrint(); break;
        case 'exit': this.next(); if (this.isOp('(')) this.parseCallArgs(); return { k: 'Exit', line: t.line };
        case 'pass': this.next(); return { k: 'Pass', line: t.line };
      }
    }
    if (this.isType('name') && this.isOp('=')) {
      // x := 1 / x = 1 的裸赋值
    }
    return this.parseExprStatement();
  };

  Parser.prototype.looksLikeFuncDecl = function () {
    var p = this.peek(2);
    return p && (p.t === 'op' && (p.v === '(' || p.v === '{' || p.v === ':') || p.t === 'nl' || p.t === 'name');
  };
  Parser.prototype.deferFollows = function () {
    var p = this.peek(1);
    return p && (p.t === 'op' && (p.v === '{' || p.v === ':') || p.t === 'nl');
  };
  Parser.prototype.matchFollows = function () {
    var p = this.peek(1);
    return p && !(p.t === 'op' && (p.v === '=' || p.v === '.' || p.v === '(' || p.v === '['));
  };

  Parser.prototype.parseVarDecl = function (kind) {
    var t = this.next();
    var names = [];
    do {
      var nm = this.next();
      if (!nm || nm.t !== 'name') throw ParseError('变量声明缺少名字', nm || t);
      if (this.isOp(':')) { this.next(); this.skipTypeAnno(); }
      var init = null;
      if (this.isOp('=') || this.isOp(':=')) { this.next(); init = this.parseExpr(); }
      names.push({ name: nm.v, init: init });
      if (!this.isOp(',')) break;
      this.next();
    } while (true);
    return { k: 'VarDecl', kind: kind, vars: names, line: t.line };
  };

  Parser.prototype.skipTypeAnno = function () {
    // 类型注解只作提示，丢弃
    if (this.isType('name')) { this.next(); }
    while (this.isOp('.') && this.isType('name', 1)) { this.next(); this.next(); }
    while (this.isOp('|') || this.isOp('&')) { this.next(); if (this.isType('name')) this.next(); }
    if (this.isOp('[')) { var d = 1; this.next(); while (d > 0 && !this.isType('eof')) { if (this.isOp('[')) d++; else if (this.isOp(']')) d--; this.next(); } }
    if (this.isOp('?')) this.next();
  };

  Parser.prototype.parseSet = function () {
    var t = this.next();
    var target = this.parsePostfix(this.parsePrimary());
    var op = '=';
    var n = this.next();
    if (n.t === 'op' && ['=', ':=', '+=', '-=', '*=', '/=', '%='].indexOf(n.v) >= 0) op = n.v === ':=' ? '=' : n.v;
    else throw ParseError("set 之后期望 '='", n);
    var value = this.parseExpr();
    return { k: 'Assign', target: target, op: op, value: value, line: t.line };
  };

  Parser.prototype.parseScopedSet = function (scope) {
    var t = this.next();
    if (!this.isName('set')) {
      // global/nonlocal 后直接跟名字也接受
      var nm0 = this.next();
      this.eatOp('=');
      return { k: 'Assign', target: { k: 'Var', name: nm0.v }, op: '=', value: this.parseExpr(), scope: scope, line: t.line };
    }
    this.next();
    var target = this.parsePostfix(this.parsePrimary());
    var op = '=';
    if (this.isOp('=') || this.isOp(':=')) { this.next(); op = '='; }
    else {
      var n = this.next();
      if (n.t === 'op' && ['+=', '-=', '*=', '/=', '%='].indexOf(n.v) >= 0) op = n.v;
      else throw ParseError("期望 '='", n);
    }
    return { k: 'Assign', target: target, op: op, value: this.parseExpr(), scope: scope, line: t.line };
  };

  Parser.prototype.parseIf = function (negate) {
    var t = this.next();
    var cond = this.parseExpr();
    if (negate) cond = { k: 'Unary', op: 'not', expr: cond };
    var body = this.parseSuite();
    var elifs = [];
    var elseBody = null;
    while (true) {
      if (this.isName('elif') || this.isName('elseif') || this.isName('else if')) {
        this.next();
        if (this.isName('if')) this.next();
        var c = this.parseExpr();
        var b = this.parseSuite();
        elifs.push({ cond: c, body: b });
        continue;
      }
      if (this.isName('else')) {
        this.next();
        if (this.isName('if')) {
          this.next();
          elifs.push({ cond: this.parseExpr(), body: this.parseSuite() });
          continue;
        }
        elseBody = this.parseSuite();
        break;
      }
      break;
    }
    return { k: 'If', cond: cond, body: body, elifs: elifs, elseBody: elseBody, line: t.line };
  };

  Parser.prototype.parseWhile = function () {
    var t = this.next();
    var cond = this.parseExpr();
    return { k: 'While', cond: cond, body: this.parseSuite(), line: t.line };
  };

  Parser.prototype.parseLoop = function () {
    var t = this.next();
    return { k: 'While', cond: { k: 'Bool', v: true }, body: this.parseSuite(), line: t.line };
  };

  Parser.prototype.parseDo = function () {
    var t = this.next();
    var body = this.parseSuite();
    var until = true;
    if (this.isName('until')) this.next();
    else if (this.isName('while')) { this.next(); until = false; }
    var cond = this.parseExpr();
    return { k: 'DoWhile', body: body, cond: cond, until: until, line: t.line };
  };

  Parser.prototype.parseFor = function () {
    var t = this.next();
    this.eatName('each');
    var first = this.next();
    if (!first || first.t !== 'name') throw ParseError('for 循环缺少变量名', first || t);
    var name = first.v;
    if (this.isOp('=')) {
      // C 风格：for i = 0; i < 3; i++
      this.next();
      var init = { k: 'VarDecl', kind: 'var', vars: [{ name: name, init: this.parseExpr() }], line: t.line };
      this.expectOp(';');
      var cond = this.parseExpr();
      this.expectOp(';');
      var step = this.parseExprStatement();
      return { k: 'ForC', init: init, cond: cond, step: step, body: this.parseSuite(), line: t.line };
    }
    if (!(this.isName('in') || this.isName('of') || this.isName('属于'))) {
      throw ParseError("for 循环缺少 in / of", this.peek());
    }
    this.next();
    var iter = this.parseExpr();
    return { k: 'ForIn', name: name, iter: iter, body: this.parseSuite(), line: t.line };
  };

  Parser.prototype.parseFunc = function () {
    var t = this.next();
    var nm = this.next();
    if (!nm || nm.t !== 'name') throw ParseError('函数缺少名字', nm || t);
    var params = [];
    if (this.isOp('(')) {
      this.next();
      this.skipNL();
      while (!this.isOp(')') && !this.isType('eof')) {
        var p = this.next();
        if (!p || p.t !== 'name') throw ParseError('参数名非法', p || nm);
        if (this.isOp(':')) { this.next(); this.skipTypeAnno(); }
        if (this.isOp('=')) { this.next(); this.parseExpr(); } // 默认参数暂不生效
        params.push(p.v);
        this.skipNL();
        if (this.isOp(',')) { this.next(); this.skipNL(); continue; }
        break;
      }
      this.expectOp(')');
    } else if (this.isType('name')) {
      while (this.isType('name')) {
        params.push(this.next().v);
        if (this.isOp(',')) this.next(); else break;
      }
    } else if (this.isOp(',') || this.isOp('{') || this.isOp(':') || this.isType('nl')) {
      // 无参数
    }
    if (this.isOp('->')) { this.next(); this.skipTypeAnno(); }
    var body = this.parseSuite();
    return { k: 'FuncDef', name: nm.v, params: params, body: body, line: t.line };
  };

  Parser.prototype.parseClass = function () {
    var t = this.next();
    var nm = this.next();
    var sup = null;
    if (this.isOp('(')) { this.next(); if (this.isType('name')) sup = this.next().v; this.expectOp(')'); }
    else if (this.isName('extends')) { this.next(); if (this.isType('name')) sup = this.next().v; }
    else if (this.isOp(':')) { this.next(); if (this.isType('name')) sup = this.next().v; }
    var body = this.parseSuite();
    return { k: 'ClassDef', name: nm.v, superName: sup, body: body, line: t.line };
  };

  Parser.prototype.parseStruct = function () {
    var t = this.next();
    var nm = this.next();
    var fields = [];
    var body = this.parseSuite();
    for (var i = 0; i < body.length; i++) {
      var st = body[i];
      if (st.k === 'VarDecl') {
        for (var j = 0; j < st.vars.length; j++) fields.push({ name: st.vars[j].name, init: st.vars[j].init });
      }
    }
    return { k: 'StructDef', name: nm.v, fields: fields, line: t.line };
  };

  Parser.prototype.parseEnum = function () {
    var t = this.next();
    var nm = this.next();
    var members = [];
    var braced = this.isOp('{');
    if (braced) this.next();
    this.skipSeps();
    if (!braced && this.isType('indent')) { this.next(); this.skipSeps(); }
    var nextVal = 0;
    while (true) {
      this.skipSeps();
      if (braced && this.isOp('}')) { this.next(); break; }
      if (!braced && this.isType('dedent')) { this.next(); break; }
      if (this.isType('eof')) break;
      if (!this.isType('name')) { this.next(); continue; }
      var mem = this.next().v;
      if (this.isOp('=')) {
        this.next();
        var sign = 1;
        if (this.isOp('-')) { this.next(); sign = -1; }
        var nn = this.next();
        if (!nn || nn.t !== 'num') throw ParseError('枚举值必须是整数字面量', nn || t);
        nextVal = nn.v.v * sign;
      }
      members.push({ name: mem, value: nextVal });
      nextVal++;
      if (this.isOp(',') || this.isOp(';')) this.next();
    }
    if (!braced && this.isType('dedent')) this.next();
    return { k: 'EnumDef', name: nm.v, members: members, line: t.line };
  };

  Parser.prototype.parseException = function () {
    var t = this.next();
    var nm = this.next();
    return { k: 'ExceptionDef', name: nm.v, line: t.line };
  };

  Parser.prototype.parseTry = function () {
    var t = this.next();
    var body = this.parseSuite();
    var catches = [];
    var finallyBody = null;
    while (true) {
      if (this.isName('catch') || this.isName('except')) {
        this.next();
        var typeName = null, varName = null;
        if (this.isOp('(')) {
          this.next();
          if (this.isType('name')) {
            var p1 = this.next().v;
            if (this.isOp(',')) { this.next(); typeName = p1; varName = this.next().v; }
            else varName = p1;
          }
          this.expectOp(')');
        } else if (this.isType('name')) {
          var a = this.next().v;
          if (this.isOp(',')) { this.next(); typeName = a; varName = this.next().v; }
          else if (this.isType('name')) { typeName = a; varName = this.next().v; }
          else if (this.isOp('{') || this.isOp(':') || this.isType('nl')) varName = a;
          else varName = a;
        }
        if (this.isName('as')) { this.next(); if (this.isType('name')) varName = this.next().v; }
        var cbody = this.parseSuite();
        catches.push({ type: typeName, name: varName, body: cbody });
        continue;
      }
      if (this.isName('finally')) {
        this.next();
        finallyBody = this.parseSuite();
        break;
      }
      break;
    }
    return { k: 'Try', body: body, catches: catches, finallyBody: finallyBody, line: t.line };
  };

  Parser.prototype.parseRaise = function () {
    var t = this.next();
    var exc = null;
    if (!this.isType('nl') && !this.isType('dedent') && !this.isType('eof') && !this.isOp('}')) {
      exc = this.parseExpr();
    }
    var cause = null;
    if (this.isName('from')) { this.next(); cause = this.parseExpr(); }
    return { k: 'Raise', exc: exc, cause: cause, line: t.line };
  };

  Parser.prototype.parseReturn = function () {
    var t = this.next();
    var v = null;
    if (!this.isType('nl') && !this.isType('dedent') && !this.isType('eof') && !this.isOp('}')) v = this.parseExpr();
    return { k: 'Return', value: v, line: t.line };
  };

  Parser.prototype.parseMatch = function () {
    var t = this.next();
    var value = this.parseExpr();
    var braced = this.isOp('{');
    if (braced) this.next();
    this.skipSeps();
    if (!braced && this.isType('indent')) { this.next(); this.skipSeps(); }
    var cases = [], elseBody = null;
    while (true) {
      this.skipSeps();
      if (braced && this.isOp('}')) { this.next(); break; }
      if (!braced && this.isType('dedent')) { this.next(); break; }
      if (this.isType('eof')) break;
      if (this.isName('case')) {
        this.next();
        var pat = this.parseExpr();
        var cbody = this.parseSuite();
        cases.push({ pattern: pat, body: cbody });
        continue;
      }
      if (this.isName('else') || this.isName('default')) {
        this.next();
        elseBody = this.parseSuite();
        continue;
      }
      break;
    }
    return { k: 'Match', value: value, cases: cases, elseBody: elseBody, line: t.line };
  };

  Parser.prototype.parseImport = function () {
    var t = this.next();
    var path = [];
    var nm = this.next();
    if (!nm || nm.t !== 'name') throw ParseError('import 缺少模块名', nm || t);
    path.push(nm.v);
    while (this.isOp('.')) { this.next(); var s = this.next(); path.push(s.v); }
    var alias = null;
    if (this.isName('as')) { this.next(); alias = this.next().v; }
    return { k: 'Import', path: path, alias: alias, line: t.line };
  };

  Parser.prototype.parseFromImport = function () {
    var t = this.next();
    var path = [];
    if (this.isOp('.')) {
      var dots = 0;
      while (this.isOp('.')) { this.next(); dots++; }
      path.push('.'.repeat(dots) + (this.isType('name') ? this.next().v : ''));
    } else {
      path.push(this.next().v);
    }
    while (this.isOp('.')) { this.next(); path.push(this.next().v); }
    this.eatName('import');
    var names = [];
    if (this.isOp('*')) { this.next(); names.push('*'); }
    else {
      while (this.isType('name')) {
        var n = this.next().v;
        if (this.isName('as')) { this.next(); var al = this.next().v; names.push(n + ' as ' + al); }
        else names.push(n);
        if (this.isOp(',')) this.next(); else break;
      }
    }
    return { k: 'FromImport', path: path, names: names, line: t.line };
  };

  Parser.prototype.parseUse = function () {
    var t = this.next();
    var path = [];
    if (this.isType('name')) path.push(this.next().v);
    while (this.isOp('.')) { this.next(); if (this.isType('name')) path.push(this.next().v); }
    return { k: 'Use', path: path, line: t.line };
  };

  Parser.prototype.parseExport = function () {
    var t = this.next();
    if (this.isOp('{')) {
      this.next();
      var names = [];
      while (!this.isOp('}') && !this.isType('eof')) {
        if (this.isType('name')) names.push(this.next().v);
        else this.next();
      }
      this.expectOp('}');
      return { k: 'Export', names: names, line: t.line };
    }
    if (this.isType('name')) return { k: 'Export', names: [this.next().v], line: t.line };
    if (this.isType('nl') || this.isType('eof')) return { k: 'Export', names: ['*'], line: t.line };
    return { k: 'Export', names: [], line: t.line };
  };

  Parser.prototype.parseDefer = function () {
    var t = this.next();
    return { k: 'Defer', body: this.parseSuite(), line: t.line };
  };

  Parser.prototype.parseBarePrint = function () {
    var t = this.next();
    var args = [];
    if (!this.isType('nl') && !this.isType('dedent') && !this.isType('eof')) {
      args.push(this.parseExpr());
      while (this.isOp(',')) { this.next(); args.push(this.parseExpr()); }
    }
    return { k: 'ExprStmt', expr: { k: 'Call', callee: { k: 'Var', name: 'print' }, args: args, line: t.line }, line: t.line };
  };

  Parser.prototype.parseExprStatement = function () {
    var t = this.peek();
    var left = this.parseExpr();
    if (this.isOp('=') || this.isOp(':=') || this.isOp('+=') || this.isOp('-=') || this.isOp('*=') || this.isOp('/=') || this.isOp('%=')) {
      var o = this.next().v;
      if (o === ':=') o = '=';
      return { k: 'Assign', target: left, op: o, value: this.parseExpr(), line: t.line };
    }
    return { k: 'ExprStmt', expr: left, line: t.line };
  };

  // ---------------- 表达式 ----------------
  var PREC = {
    '?': 1,
    '|>': 2,
    'or': 3, '||': 3,
    'and': 4, '&&': 4,
    '==': 6, '!=': 6, '<>': 6, '<': 6, '<=': 6, '>': 6, '>=': 6,
    '+': 7, '-': 7,
    '*': 8, '/': 8, '%': 8, '**': 9,
    '..': 10
  };

  Parser.prototype.parseExpr = function (minPrec) {
    if (minPrec === undefined) minPrec = 1;
    var left = this.parseUnary();
    while (true) {
      var t = this.peek();
      var op = null;
      if (t.t === 'op') op = t.v;
      else if (t.t === 'name' && (t.v === 'and' || t.v === 'or' || t.v === 'not')) op = t.v;
      if (!op || !PREC[op]) break;
      var prec = PREC[op];
      if (prec < minPrec) break;
      if (op === '?') {
        this.next();
        var a = this.parseExpr(1);
        if (!this.isOp(':')) throw ParseError("三元表达式缺少 ':'", this.peek());
        this.next();
        var b = this.parseExpr(1);
        left = { k: 'Ternary', cond: left, a: a, b: b };
        continue;
      }
      this.next();
      if (op === '|>') {
        var right = this.parseExpr(prec + 1);
        if (right.k === 'Call') {
          right.args.unshift(left);
          left = right;
        } else {
          left = { k: 'Call', callee: right, args: [left] };
        }
        continue;
      }
      var rhs = this.parseExpr(prec + 1);
      left = { k: 'Binary', op: op, left: left, right: rhs };
    }
    return left;
  };

  Parser.prototype.parseUnary = function () {
    var t = this.peek();
    if (t.t === 'op' && (t.v === '-' || t.v === '+' || t.v === '!' || t.v === '~')) {
      this.next();
      return { k: 'Unary', op: t.v === '!' ? 'not' : t.v, expr: this.parseUnary() };
    }
    if (t.t === 'name' && t.v === 'not') {
      this.next();
      return { k: 'Unary', op: 'not', expr: this.parseUnary() };
    }
    if (t.t === 'op' && (t.v === '++' || t.v === '--')) {
      this.next();
      var target = this.parsePostfix(this.parsePrimary());
      return { k: 'Assign', target: target, op: t.v === '++' ? '+=' : '-=', value: { k: 'Num', v: 1, f: false }, line: t.line };
    }
    if (t.t === 'name' && t.v === 'new') {
      this.next();
      var cls = this.parsePostfix(this.parsePrimary());
      if (cls.k === 'Call') return { k: 'New', cls: cls.callee, args: cls.args, line: t.line };
      return { k: 'New', cls: cls, args: [], line: t.line };
    }
    if (t.t === 'name' && t.v === 'await') {
      this.next();
      return this.parseUnary();
    }
    return this.parsePostfix(this.parsePrimary());
  };

  Parser.prototype.parsePostfix = function (left) {
    while (true) {
      var t = this.peek();
      if (t.t === 'op' && t.v === '(') {
        var args = this.parseCallArgs();
        left = { k: 'Call', callee: left, args: args, line: t.line };
        continue;
      }
      if (t.t === 'op' && t.v === '[') {
        this.next();
        this.skipNL();
        var idx = null;
        if (!this.isOp(':')) idx = this.parseExpr(1);
        this.skipNL();
        if (this.isOp(':')) {
          this.next();
          this.skipNL();
          var end = null;
          if (!this.isOp(':') && !this.isOp(']')) end = this.parseExpr(1);
          this.skipNL();
          var step = null;
          if (this.isOp(':')) { this.next(); this.skipNL(); if (!this.isOp(']')) step = this.parseExpr(1); this.skipNL(); }
          this.expectOp(']');
          left = { k: 'Slice', obj: left, start: idx, end: end, step: step };
          continue;
        }
        this.expectOp(']');
        left = { k: 'Index', obj: left, index: idx };
        continue;
      }
      if (t.t === 'op' && (t.v === '.' || t.v === '?.')) {
        this.next();
        var nm = this.next();
        if (!nm || nm.t !== 'name') throw ParseError('属性访问缺少名字', nm || t);
        left = { k: 'Attr', obj: left, name: nm.v };
        continue;
      }
      if (t.t === 'op' && (t.v === '++' || t.v === '--')) {
        this.next();
        left = { k: 'Assign', target: left, op: t.v === '++' ? '+=' : '-=', value: { k: 'Num', v: 1, f: false }, postfix: true };
        continue;
      }
      break;
    }
    return left;
  };

  Parser.prototype.parseCallArgs = function () {
    this.expectOp('(');
    this.skipNL();
    var args = [];
    while (!this.isOp(')') && !this.isType('eof')) {
      args.push(this.parseExpr(1));
      this.skipNL();
      if (this.isOp(',')) { this.next(); this.skipNL(); continue; }
      break;
    }
    this.expectOp(')');
    return args;
  };

  Parser.prototype.parsePrimary = function () {
    var t = this.next();
    if (t.t === 'num') return { k: 'Num', v: t.v.v, f: t.v.f, line: t.line };
    if (t.t === 'str') return this.makeStr(t);
    if (t.t === 'name') {
      if (t.v === 'true') return { k: 'Bool', v: true };
      if (t.v === 'false') return { k: 'Bool', v: false };
      if (t.v === 'none' || t.v === 'null' || t.v === 'nil') return { k: 'Null' };
      if (t.v === 'self' || t.v === 'this') return { k: 'Var', name: 'self' };
      if (t.v === 'func' || t.v === 'def') {
        var params = [];
        if (this.isOp('(')) {
          this.next();
          while (!this.isOp(')') && !this.isType('eof')) {
            if (this.isType('name')) params.push(this.next().v);
            else this.next();
            if (this.isOp(',')) this.next(); else break;
          }
          this.expectOp(')');
        }
        return { k: 'Lambda', params: params, body: this.parseSuite(), line: t.line };
      }
      if (t.v === 'super') {
        var sup = { k: 'Super' };
        if (this.isOp('(')) { this.next(); this.expectOp(')'); }
        return sup;
      }
      return { k: 'Var', name: t.v, line: t.line };
    }
    if (t.t === 'op' && t.v === '(') {
      this.skipNL();
      if (this.isOp(')')) { this.next(); return { k: 'Tuple', items: [] }; }
      var first = this.parseExpr(1);
      this.skipNL();
      if (this.isOp(',')) {
        var items = [first];
        while (this.isOp(',')) { this.next(); this.skipNL(); if (this.isOp(')')) break; items.push(this.parseExpr(1)); this.skipNL(); }
        this.expectOp(')');
        return { k: 'Tuple', items: items };
      }
      this.expectOp(')');
      return first;
    }
    if (t.t === 'op' && t.v === '[') {
      this.skipNL();
      var arr = [];
      while (!this.isOp(']') && !this.isType('eof')) {
        arr.push(this.parseExpr(1));
        this.skipNL();
        if (this.isOp(',')) { this.next(); this.skipNL(); continue; }
        break;
      }
      this.expectOp(']');
      return { k: 'ArrayLit', items: arr, line: t.line };
    }
    if (t.t === 'op' && t.v === '{') {
      // 字典字面量
      var pairs = [];
      this.skipNL();
      while (!this.isOp('}') && !this.isType('eof')) {
        var key = this.parseExpr(1);
        this.expectOp(':');
        this.skipNL();
        var val = this.parseExpr(1);
        pairs.push({ key: key, value: val });
        this.skipNL();
        if (this.isOp(',')) { this.next(); this.skipNL(); continue; }
        break;
      }
      this.expectOp('}');
      return { k: 'DictLit', pairs: pairs, line: t.line };
    }
    throw ParseError('无法解析的表达式：' + this.describe(t), t);
  };

  Parser.prototype.makeStr = function (t) {
    var body = t.v;
    var parts = [];
    var buf = '';
    var i = 0;
    while (i < body.length) {
      var ch = body[i];
      if (ch === '\uE000') { buf += '{'; i++; continue; }
      if (ch === '\uE001') { buf += '}'; i++; continue; }
      if (ch === '{') {
        var close = body.indexOf('}', i + 1);
        if (close < 0) { buf += ch; i++; continue; }
        var code = body.slice(i + 1, close);
        if (buf) { parts.push({ s: buf }); buf = ''; }
        try {
          var sub = new Parser(IM.tokenize(code));
          var expr = sub.parseExpr(1);
          parts.push({ e: expr });
        } catch (err) {
          parts.push({ s: '{' + code + '}' });
        }
        i = close + 1;
        continue;
      }
      buf += ch; i++;
    }
    if (buf) parts.push({ s: buf });
    return { k: 'Str', parts: parts, line: t.line };
  };

  Parser.prototype.parseExpressionOnly = function () {
    this.skipSeps();
    var e = this.parseExpr(1);
    return e;
  };

  IM.parse = function (src) {
    // 头部标记行：important<<DAY<<english("English"):
    src = src.replace(/^[ \t]*important<<[^\n]*/g, '');
    var toks = IM.tokenize(src);
    var p = new Parser(toks, src);
    return p.parseProgram();
  };
  IM.Parser = Parser;
  IM.ParseError = ParseError;
})(typeof window !== 'undefined' ? window : globalThis);
