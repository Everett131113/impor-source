/* imporc.js — Impor → JavaScript 编译器（浏览器 / Node 通用，零依赖）
 *
 * 为什么不用 impor_native.exe ast：单次调用要 5–20 秒，没法做热更新。
 * 这里自己实现词法 + 语法 + 代码生成，一次编译 10 ms 量级。
 *
 * 用法：
 *   浏览器：先引入本文件，再调 ImporCompiler.compile(src)
 *   Node  ：require("./imporc.js").compile(src)
 *
 * 支持：var/set/const、if/elif/else、while、for-in、def、lambda、class/继承/super、
 *       exception/try/catch/finally、enum、match/case/default、字符串插值、list/dict、
 *       全部运算符、import（单包时忽略）
 * 明确不支持（报错，不静默）：struct、with、装饰器、async、推导式、默认参数
 */
(function (global) {
  "use strict";

  var O = "{", C = "}";

  var KEYWORDS = ["var", "set", "const", "if", "elif", "else", "while", "for", "in", "def",
    "class", "return", "raise", "try", "catch", "finally", "exception", "enum", "match",
    "case", "default", "import", "from", "as", "export", "interface", "struct", "with",
    "and", "or", "not", "none", "true", "false", "lambda", "new", "super", "self",
    "break", "continue", "pass"];

  var TWO_CHAR_OPS = ["==", "!=", "<=", ">=", "+=", "-=", "*=", "/=", "%=", "->"];
  var ONE_CHAR_OPS = "+-*/%<>=()[]{},:.";

  var ERRORS = [];

  function err(msg, line) {
    ERRORS.push({ msg: msg, line: line });
    return "/* 编译错误：" + msg + " */";
  }

  /* ======================= 词法 ======================= */

  function Lexer(src) {
    this.src = src;
    this.i = 0;
    this.line = 1;
    this.tokens = [];
    this.indents = [0];
    this.paren = 0;
    this.atLineStart = true;
  }

  Lexer.prototype.tokenize = function () {
    var s = this.src;
    var n = s.length;
    while (this.i < n) {
      if (this.atLineStart && this.paren === 0) {
        this.handleIndent();
      }
      var ch = s[this.i];
      if (ch === "\n") {
        this.i++;
        this.line++;
        if (this.paren === 0) this.emit("nl", "\n");
        this.atLineStart = true;
        continue;
      }
      if (ch === "\r") { this.i++; continue; }
      if (ch === " " || ch === "\t") { this.i++; continue; }
      this.atLineStart = false;
      if (ch === "/" && s[this.i + 1] === "/") { this.skipLine(); continue; }
      if (ch === "#") { this.skipLine(); continue; }
      if (ch >= "0" && ch <= "9") { this.readNumber(); continue; }
      if (ch === '"' || ch === "'") { this.readString(ch); continue; }
      if (this.isIdStart(ch)) { this.readIdent(); continue; }
      this.readOp();
    }
    // 收尾
    if (this.tokens.length === 0 || this.lastType() !== "nl") this.emit("nl", "\n");
    while (this.indents.length > 1) {
      this.indents.pop();
      this.emit("dedent", "");
    }
    this.emit("eof", "");
    return this.tokens;
  };

  Lexer.prototype.lastType = function () {
    return this.tokens.length ? this.tokens[this.tokens.length - 1].t : "";
  };

  Lexer.prototype.emit = function (t, v) {
    this.tokens.push({ t: t, v: v, line: this.line });
  };

  Lexer.prototype.skipLine = function () {
    while (this.i < this.src.length && this.src[this.i] !== "\n") this.i++;
  };

  Lexer.prototype.handleIndent = function () {
    var s = this.src;
    var j = this.i;
    var w = 0;
    while (j < s.length && (s[j] === " " || s[j] === "\t")) {
      w += s[j] === "\t" ? 4 : 1;
      j++;
    }
    // 空行 / 文件尾：不算缩进，交给主循环
    if (j >= s.length) { this.i = j; return false; }
    if (s[j] === "\n" || s[j] === "\r") { this.i = j; return false; }
    this.i = j;
    this.atLineStart = false;
    var cur = this.indents[this.indents.length - 1];
    if (w > cur) {
      this.indents.push(w);
      this.emit("indent", w);
    } else if (w < cur) {
      while (this.indents.length > 1 && this.indents[this.indents.length - 1] > w) {
        this.indents.pop();
        this.emit("dedent", w);
      }
    }
    return false;
  };

  Lexer.prototype.readNumber = function () {
    var s = this.src, st = this.i;
    var isFloat = false;
    while (this.i < s.length) {
      var c = s[this.i];
      if (c >= "0" && c <= "9") { this.i++; continue; }
      if (c === "." && s[this.i + 1] >= "0" && s[this.i + 1] <= "9" && !isFloat) { isFloat = true; this.i++; continue; }
      if ((c === "e" || c === "E") && (s[this.i + 1] === "+" || s[this.i + 1] === "-" || (s[this.i + 1] >= "0" && s[this.i + 1] <= "9"))) {
        isFloat = true; this.i += 2; continue;
      }
      break;
    }
    this.emit("num", s.slice(st, this.i));
  };

  Lexer.prototype.readString = function (q) {
    var s = this.src;
    var st = this.i;
    this.i++;
    var out = "";
    while (this.i < s.length) {
      var c = s[this.i];
      if (c === "\\") {
        var nx = s[this.i + 1];
        if (nx === "\\") { out += "\\\\"; this.i += 2; continue; }
        if (nx === '"') { out += '"'; this.i += 2; continue; }
        if (nx === "'") { out += "'"; this.i += 2; continue; }
        if (nx === "n") { out += "\\n"; this.i += 2; continue; }
        if (nx === "t") { out += "\\t"; this.i += 2; continue; }
        if (nx === "r") { out += "\\r"; this.i += 2; continue; }
        if (nx === "{" || nx === "}") { out += nx; this.i += 2; continue; }
        out += c;
        this.i++;
        continue;
      }
      if (c === q) { this.i++; break; }
      if (c === "\n") { break; }
      out += c;
      this.i++;
    }
    this.emit("str", out);
  };

  Lexer.prototype.isIdStart = function (ch) {
    return /[A-Za-z_\u00a0-\uffff]/.test(ch);
  };
  Lexer.prototype.isIdPart = function (ch) {
    return /[A-Za-z0-9_\u00a0-\uffff]/.test(ch);
  };

  Lexer.prototype.readIdent = function () {
    var s = this.src, st = this.i;
    while (this.i < s.length && this.isIdPart(s[this.i])) this.i++;
    var word = s.slice(st, this.i);
    if (KEYWORDS.indexOf(word) >= 0) this.emit("kw", word);
    else this.emit("id", word);
  };

  Lexer.prototype.readOp = function () {
    var s = this.src;
    var two = s.substr(this.i, 2);
    if (TWO_CHAR_OPS.indexOf(two) >= 0) {
      this.i += 2;
      if (two === "(") this.paren++;
      this.emit("op", two);
      return;
    }
    var one = s[this.i];
    if (ONE_CHAR_OPS.indexOf(one) >= 0) {
      this.i++;
      if (one === "(" || one === "[" || one === O) this.paren++;
      if (one === ")" || one === "]" || one === C) this.paren = Math.max(0, this.paren - 1);
      this.emit("op", one);
      return;
    }
    this.i++;
    this.emit("unknown", one);
  };

  /* ======================= 语法 ======================= */

  function Parser(tokens) {
    this.ts = tokens;
    this.p = 0;
  }

  Parser.prototype.peek = function (k) {
    return this.ts[this.p + (k || 0)] || { t: "eof", v: "" };
  };
  Parser.prototype.next = function () {
    return this.ts[this.p++] || { t: "eof", v: "" };
  };
  Parser.prototype.isKw = function (w) {
    var t = this.peek();
    return t.t === "kw" && t.v === w;
  };
  Parser.prototype.isOp = function (w) {
    var t = this.peek();
    return t.t === "op" && t.v === w;
  };
  Parser.prototype.eatKw = function (w) {
    if (this.isKw(w)) { this.p++; return true; }
    return false;
  };
  Parser.prototype.eatOp = function (w) {
    if (this.isOp(w)) { this.p++; return true; }
    return false;
  };
  Parser.prototype.expectOp = function (w) {
    if (this.isOp(w)) { this.p++; return true; }
    err("这里应该是 " + w + "，实际是 " + this.peek().v, this.peek().line);
    return false;
  };
  Parser.prototype.skipNl = function () {
    while (this.peek().t === "nl") this.p++;
  };

  Parser.prototype.parseProgram = function () {
    var kids = [];
    this.skipNl();
    while (this.peek().t !== "eof") {
      var s = this.parseStatement();
      if (s) kids.push(s);
      this.skipNl();
    }
    return { kind: "program", kids: kids };
  };

  // 块：{ ... } / : + 缩进 / 单行语句
  Parser.prototype.parseBlock = function () {
    var kids = [];
    if (this.isOp(O)) {
      this.next();
      this.skipNl();
      while (!this.isOp(C) && this.peek().t !== "eof") {
        var s = this.parseStatement();
        if (s) kids.push(s);
        this.skipNl();
      }
      this.expectOp(C);
      return { kind: "block", kids: kids };
    }
    if (this.isOp(":")) {
      this.next();
      if (this.peek().t === "nl") {
        this.skipNl();
        if (this.peek().t === "indent") {
          this.next();
          while (this.peek().t !== "dedent" && this.peek().t !== "eof") {
            var s2 = this.parseStatement();
            if (s2) kids.push(s2);
            this.skipNl();
          }
          if (this.peek().t === "dedent") this.next();
        }
      } else {
        var s3 = this.parseStatement();
        if (s3) kids.push(s3);
      }
      return { kind: "block", kids: kids };
    }
    // 单行块：if x > 0 print("正")
    var s4 = this.parseStatement();
    if (s4) kids.push(s4);
    return { kind: "block", kids: kids };
  };

  Parser.prototype.parseStatement = function () {
    this.skipNl();
    var t = this.peek();
    var line = t.line;
    if (t.t === "kw") {
      switch (t.v) {
        case "var":
        case "const": {
          this.next();
          var nm = this.next();
          if (nm.t !== "id") return err("var 后面要跟变量名", line);
          var init = null;
          if (this.eatOp("=")) init = this.parseExpr();
          return { kind: "var", name: nm.v, kids: init ? [init] : [], line: line };
        }
        case "set": {
          this.next();
          var tgt = this.parsePostfix();
          var op = "=";
          if (this.peek().t === "op" && /^[+\-*\/%]?=$/.test(this.peek().v)) {
            op = this.next().v;
          } else {
            return err("set 后面要跟 = 或复合赋值", line);
          }
          var val = this.parseExpr();
          return { kind: "assign", op: op, kids: [tgt, val], line: line };
        }
        case "if": return this.parseIf();
        case "while": {
          this.next();
          var cond = this.parseExpr();
          var body = this.parseBlock();
          return { kind: "while", kids: [cond, body], line: line };
        }
        case "for": {
          this.next();
          var v = this.next();
          if (v.t !== "id") return err("for 后面要跟循环变量", line);
          if (!this.eatKw("in")) return err("for 变量后面要跟 in", line);
          var it = this.parseExpr();
          var body2 = this.parseBlock();
          return { kind: "for", kids: [{ kind: "id", name: v.v }, it, body2], line: line };
        }
        case "def": {
          this.next();
          var fname = this.next();
          if (fname.t !== "id") return err("def 后面要跟函数名", line);
          var params = this.parseParams();
          if (this.eatOp("->")) this.parseTypeName();
          var body3 = this.parseBlock();
          return { kind: "def", name: fname.v, kids: [params, body3], line: line };
        }
        case "class": {
          this.next();
          var cname = this.next();
          if (cname.t !== "id") return err("class 后面要跟类名", line);
          var heads = [];
          if (this.isOp("(")) {
            this.next();
            var base = this.next();
            if (base.t === "id") heads.push({ kind: "id", name: base.v });
            this.skipNl();
            this.expectOp(")");
          }
          var cbody = this.parseBlock();
          return { kind: "class", name: cname.v, kids: heads.concat([cbody]), line: line };
        }
        case "exception": {
          this.next();
          var ename = this.next();
          if (ename.t !== "id") return err("exception 后面要跟异常名", line);
          return { kind: "exception", name: ename.v, kids: [], line: line };
        }
        case "enum": {
          this.next();
          var nm2 = this.next();
          var body4 = this.parseBlock();
          var items = [];
          for (var i = 0; i < body4.kids.length; i++) {
            var k = body4.kids[i];
            if (k.kind === "var" || k.kind === "expr_stmt") {
              items.push({ kind: "var", name: k.name || (k.kids && k.kids[0] && k.kids[0].name) || "X", kids: [] });
            }
          }
          return { kind: "enum", name: nm2.v, kids: [{ kind: "block", kids: items }], line: line };
        }
        case "match": return this.parseMatch();
        case "try": return this.parseTry();
        case "return": {
          this.next();
          if (this.peek().t === "nl" || this.isOp(C) || this.peek().t === "eof") return { kind: "return", kids: [], line: line };
          return { kind: "return", kids: [this.parseExpr()], line: line };
        }
        case "raise": {
          this.next();
          return { kind: "raise", kids: [this.parseExpr()], line: line };
        }
        case "import": {
          this.next();
          var mod = [];
          while (this.peek().t === "id" || this.isOp(".")) {
            var tk = this.next();
            if (tk.t === "id") mod.push(tk.v);
          }
          return { kind: "import", name: mod.join("."), kids: [], line: line };
        }
        case "from": {
          this.next();
          var m2 = [];
          while (this.peek().t === "id" || this.isOp(".")) {
            var tk2 = this.next();
            if (tk2.t === "id") m2.push(tk2.v);
          }
          if (this.eatKw("import")) {
            while (this.peek().t === "id" || this.isOp(",")) this.next();
          }
          return { kind: "import", name: m2.join("."), kids: [], line: line };
        }
        case "export": {
          this.next();
          return this.parseStatement();
        }
        case "interface":
        case "struct": {
          var kindName = t.v;
          this.next();
          var iname = this.next();
          var ibody = this.parseBlock();
          if (kindName === "struct") err("struct 在 impor_web 里还不支持，用 class 代替", line);
          return { kind: kindName, name: iname.v, kids: [ibody], line: line };
        }
        case "with": {
          this.next();
          var wexpr = this.parseExpr();
          if (this.eatKw("as")) this.next();
          var wbody = this.parseBlock();
          err("with 在 impor_web 里还不支持（浏览器没有资源句柄）", line);
          return { kind: "with", kids: [wexpr, wbody], line: line };
        }
        case "break": this.next(); return { kind: "break", kids: [], line: line };
        case "continue": this.next(); return { kind: "continue", kids: [], line: line };
        case "pass": this.next(); return { kind: "pass", kids: [], line: line };
      }
    }
    if (t.t === "indent" || t.t === "dedent") { this.next(); return null; }
    // 表达式语句 / 赋值
    var e = this.parseExpr();
    var op2 = this.peek();
    if (op2.t === "op" && /^(=|\+=|-=|\*=|\/=|%=)$/.test(op2.v)) {
      this.next();
      var rhs = this.parseExpr();
      return { kind: "assign", op: op2.v, kids: [e, rhs], line: line };
    }
    return { kind: "expr_stmt", kids: [e], line: line };
  };

  Parser.prototype.parseParams = function () {
    var kids = [];
    this.expectOp("(");
    this.skipNl();
    while (!this.isOp(")") && this.peek().t !== "eof") {
      var p = this.next();
      if (p.t === "id") kids.push({ kind: "param", name: p.v });
      else if (p.t === "kw" && p.v === "self") kids.push({ kind: "param", name: "self" });
      if (this.isOp("=")) {
        err("不支持默认参数", p.line);
        this.next();
        this.parseExpr();
      }
      if (!this.eatOp(",")) break;
    }
    this.skipNl();
    this.expectOp(")");
    return { kind: "params", kids: kids };
  };

  Parser.prototype.parseTypeName = function () {
    var t = this.next();
    return t.t === "id" ? { kind: "id", name: t.v } : null;
  };

  Parser.prototype.parseIf = function () {
    var line = this.peek().line;
    this.next();
    var cond = this.parseExpr();
    var body = this.parseBlock();
    var kids = [cond, body];
    this.skipNl();
    while (true) {
      if (this.isKw("elif")) {
        var l2 = this.peek().line;
        this.next();
        var c2 = this.parseExpr();
        var b2 = this.parseBlock();
        kids.push({ kind: "elif", kids: [c2, b2], line: l2 });
        this.skipNl();
        continue;
      }
      if (this.isKw("else")) {
        this.next();
        var b3 = this.parseBlock();
        kids.push({ kind: "else", kids: [b3], line: line });
      }
      break;
    }
    return { kind: "if", kids: kids, line: line };
  };

  Parser.prototype.parseMatch = function () {
    var line = this.peek().line;
    this.next();
    var subj = this.parseExpr();
    var kids = [subj];
    this.skipNl();
    var opened = this.eatOp(O);
    this.skipNl();
    while (!this.isOp(C) && this.peek().t !== "eof") {
      if (this.isKw("case")) {
        var l2 = this.peek().line;
        this.next();
        var v = this.parseExpr();
        var b = this.parseBlock();
        kids.push({ kind: "case", kids: [v, b], line: l2 });
      } else if (this.isKw("default")) {
        this.next();
        var b2 = this.parseBlock();
        kids.push({ kind: "default", kids: [b2], line: line });
      } else {
        this.next();
      }
      this.skipNl();
    }
    if (opened) this.expectOp(C);
    return { kind: "match", kids: kids, line: line };
  };

  Parser.prototype.parseTry = function () {
    var line = this.peek().line;
    this.next();
    var body = this.parseBlock();
    var kids = [body];
    this.skipNl();
    while (this.isKw("catch")) {
      var l2 = this.peek().line;
      this.next();
      var ty = this.next();
      var vn = this.next();
      var cb = this.parseBlock();
      kids.push({ kind: "catch", kids: [{ kind: "id", name: ty.v }, { kind: "id", name: vn.t === "id" ? vn.v : "e" }, cb], line: l2 });
      this.skipNl();
    }
    if (this.isKw("finally")) {
      this.next();
      var fb = this.parseBlock();
      kids.push({ kind: "finally", kids: [fb], line: line });
    }
    return { kind: "try", kids: kids, line: line };
  };

  /* ---------------- 表达式（Pratt 分层的递归下降） ---------------- */

  Parser.prototype.parseExpr = function () {
    return this.parseOr();
  };

  Parser.prototype.parseOr = function () {
    var l = this.parseAnd();
    while (this.isKw("or")) {
      this.next();
      var r = this.parseAnd();
      l = { kind: "bin", op: "or", kids: [l, r] };
    }
    return l;
  };

  Parser.prototype.parseAnd = function () {
    var l = this.parseNot();
    while (this.isKw("and")) {
      this.next();
      var r = this.parseNot();
      l = { kind: "bin", op: "and", kids: [l, r] };
    }
    return l;
  };

  Parser.prototype.parseNot = function () {
    if (this.isKw("not")) {
      var line = this.peek().line;
      this.next();
      return { kind: "un", op: "not", kids: [this.parseNot()], line: line };
    }
    return this.parseCompare();
  };

  Parser.prototype.parseCompare = function () {
    var l = this.parseAdd();
    while (true) {
      var t = this.peek();
      var op = null;
      if (t.t === "op" && ["==", "!=", "<", "<=", ">", ">="].indexOf(t.v) >= 0) { op = t.v; this.next(); }
      else if (t.t === "kw" && t.v === "in") { op = "in"; this.next(); }
      else if (t.t === "kw" && t.v === "not" && this.peek(1).t === "kw" && this.peek(1).v === "in") { op = "not in"; this.next(); this.next(); }
      else break;
      var r = this.parseAdd();
      l = { kind: "bin", op: op, kids: [l, r] };
    }
    return l;
  };

  Parser.prototype.parseAdd = function () {
    var l = this.parseMul();
    while (this.peek().t === "op" && (this.peek().v === "+" || this.peek().v === "-")) {
      var op = this.next().v;
      var r = this.parseMul();
      l = { kind: "bin", op: op, kids: [l, r] };
    }
    return l;
  };

  Parser.prototype.parseMul = function () {
    var l = this.parseUnary();
    while (this.peek().t === "op" && (this.peek().v === "*" || this.peek().v === "/" || this.peek().v === "%")) {
      var op = this.next().v;
      var r = this.parseUnary();
      l = { kind: "bin", op: op, kids: [l, r] };
    }
    return l;
  };

  Parser.prototype.parseUnary = function () {
    if (this.isOp("-")) {
      this.next();
      return { kind: "un", op: "-", kids: [this.parseUnary()] };
    }
    if (this.isKw("new")) {
      this.next();
      var cls = this.parsePostfixNoCall();
      var args = this.parseArgs();
      return { kind: "new", kids: [cls, args] };
    }
    if (this.isKw("lambda")) {
      var line = this.peek().line;
      this.next();
      var ps = [];
      if (!this.isOp(":")) {
        while (this.peek().t === "id") {
          ps.push({ kind: "param", name: this.next().v });
          if (!this.eatOp(",")) break;
        }
      }
      this.expectOp(":");
      var bodyExpr = this.parseExpr();
      return { kind: "lambda", kids: [{ kind: "params", kids: ps }, bodyExpr], line: line };
    }
    return this.parsePostfix();
  };

  Parser.prototype.parsePostfixNoCall = function () {
    var t = this.next();
    if (t.t === "id") return { kind: "id", name: t.v };
    if (t.t === "kw" && t.v === "self") return { kind: "id", name: "self" };
    if (t.t === "kw" && t.v === "super") return { kind: "id", name: "super" };
    return { kind: "id", name: "?" };
  };

  Parser.prototype.parseArgs = function () {
    var kids = [];
    this.expectOp("(");
    this.skipNl();
    while (!this.isOp(")") && this.peek().t !== "eof") {
      kids.push(this.parseExpr());
      this.skipNl();
      if (!this.eatOp(",")) break;
      this.skipNl();
    }
    this.skipNl();
    this.expectOp(")");
    return { kind: "args", kids: kids };
  };

  Parser.prototype.parsePostfix = function () {
    var e = this.parsePrimary();
    while (true) {
      if (this.isOp("(")) {
        var args = this.parseArgs();
        e = { kind: "call", kids: [e, args] };
        continue;
      }
      if (this.isOp("[")) {
        this.next();
        var from = null;
        if (!this.isOp(":")) from = this.parseExpr();
        // 切片 s[a:b] / s[a:] / s[:b] / s[:]，native 后端本来就支持，
        // 前端编译器 2026-12-20 之前只认 s[a]，写切片会报"这里应该是 ]，实际是 :"。
        if (this.isOp(":")) {
          this.next();
          var to = null;
          if (!this.isOp("]")) to = this.parseExpr();
          this.expectOp("]");
          e = { kind: "slice", kids: [e, from, to] };
          continue;
        }
        this.expectOp("]");
        e = { kind: "index", kids: [e, from] };
        continue;
      }
      if (this.isOp(".")) {
        this.next();
        var p = this.next();
        e = { kind: "member", kids: [e, { kind: "id", name: p.v }] };
        continue;
      }
      break;
    }
    return e;
  };

  Parser.prototype.parsePrimary = function () {
    var t = this.next();
    var line = t.line;
    if (t.t === "num") return { kind: "num", value: t.v, line: line };
    if (t.t === "str") return { kind: "str", value: t.v, line: line };
    if (t.t === "id") return { kind: "id", name: t.v, line: line };
    if (t.t === "kw") {
      if (t.v === "true") return { kind: "lit", value: "true" };
      if (t.v === "false") return { kind: "lit", value: "false" };
      if (t.v === "none") return { kind: "lit", value: "none" };
      if (t.v === "self") return { kind: "id", name: "self", line: line };
      if (t.v === "super") return { kind: "id", name: "super", line: line };
      if (t.v === "not") return { kind: "un", op: "not", kids: [this.parseNot()], line: line };
      if (t.v === "new") return this.parseUnary();
      if (t.v === "lambda") { this.p--; return this.parseUnary(); }
      return err("表达式里不该出现关键字 " + t.v, line);
    }
    if (t.t === "op") {
      if (t.v === "(") {
        this.skipNl();
        var inner = this.parseExpr();
        this.skipNl();
        this.expectOp(")");
        return { kind: "group", kids: [inner], line: line };
      }
      if (t.v === "[") {
        var items = [];
        this.skipNl();
        while (!this.isOp("]") && this.peek().t !== "eof") {
          items.push(this.parseExpr());
          this.skipNl();
          if (!this.eatOp(",")) break;
          this.skipNl();
        }
        this.skipNl();
        this.expectOp("]");
        return { kind: "list", kids: items, line: line };
      }
      if (t.v === O) {
        var pairs = [];
        this.skipNl();
        while (!this.isOp(C) && this.peek().t !== "eof") {
          var k = this.parseExpr();
          this.skipNl();
          this.expectOp(":");
          var v = this.parseExpr();
          pairs.push(k); pairs.push(v);
          this.skipNl();
          if (!this.eatOp(",")) break;
          this.skipNl();
        }
        this.skipNl();
        this.expectOp(C);
        return { kind: "dict", kids: pairs, line: line };
      }
      if (t.v === "-") {
        return { kind: "un", op: "-", kids: [this.parseUnary()], line: line };
      }
    }
    return err("看不懂的记号 " + t.v, line);
  };

  /* ======================= 代码生成 ======================= */

  var RESERVED = ["var", "let", "const", "function", "class", "new", "delete", "typeof",
    "instanceof", "in", "of", "do", "switch", "case", "default", "break", "continue",
    "throw", "try", "catch", "finally", "this", "super", "null", "true", "false", "void",
    "with", "yield", "await", "async", "static", "get", "set", "enum", "export", "extends",
    "implements", "package", "private", "protected", "public", "arguments", "eval"];

  var BUILTINS = ["abs", "div", "min", "max", "round", "floor", "ceil", "clamp", "sign",
    "sum_arr", "max_arr", "min_arr", "pow", "sqrt", "type", "str", "to_str", "int", "to_num",
    "num", "chr", "ord", "len", "list", "dict", "arrappend", "arrpop", "arrfind", "arrsort",
    "arrcount", "arrrev", "arrinsert", "arrremove", "arrdup", "strsplit", "strjoin",
    "strreplace", "strfind", "strcount", "strstart", "strend", "strlines", "trim", "upper",
    "lower", "strpad", "strcut", "range", "enumerate", "map", "filter", "any", "all",
    "fileread", "filewrite", "fileappend", "filelines", "fileexists", "filelist", "filemkdir",
    "filesize", "open", "getenv", "args", "system", "exit", "input", "expect", "print",
    "sleep", "now", "clock", "randi", "seed", "hash", "json_encode", "json_decode",
    "doc", "doc_all", "el_new", "el_text", "el_html", "el_attr", "el_style", "el_add_class",
    "el_rm_class", "el_has_class", "el_toggle", "el_append", "el_remove", "el_clear",
    "el_show", "el_hide", "el_value", "el_checked", "el_focus", "el_on", "el_form",
    "store_get", "store_set", "store_rm", "timeout", "interval", "cancel", "raf",
    "fetch_json", "fetch_text", "esc", "loc", "goto", "alert",
    /* 响应式视图层（见 rt/impor_rt.js 的 VIEW） */
    "h", "txt", "raw_html", "dom_node", "each", "cell", "val", "put", "upd",
    "merge", "field", "box", "mount_app", "here", "go", "title", "on_win", "on_doc",
    "after_render", "ops_total", "ops_reset"];

  function pad(n) {
    var s = "";
    for (var i = 0; i < n; i++) s += "  ";
    return s;
  }

  function jsstr(s) {
    var t = s.replace(/\\/g, "\\\\").replace(/"/g, '\\"').replace(/\n/g, "\\n").replace(/\r/g, "\\r").replace(/\t/g, "\\t");
    return '"' + t + '"';
  }

  function jsname(n) {
    if (n === "self") return "this";
    if (RESERVED.indexOf(n) >= 0) return "_" + n;
    return n;
  }

  function Gen(classes) {
    this.classes = classes || {};
    this.locals = [new Set()];   // 作用域栈（函数级）：局部名字优先于内建
  }

  // 声明一个局部名字：之后同名的 id 一律当局部变量，不再翻成 __i.xxx
  Gen.prototype.declare = function (name) {
    if (name) this.locals[this.locals.length - 1].add(name);
  };

  Gen.prototype.isLocal = function (name) {
    for (var i = this.locals.length - 1; i >= 0; i--) if (this.locals[i].has(name)) return true;
    return false;
  };

  // 字符串插值：返回 [{t:0,text} | {t:1,expr:AST}]
  Gen.prototype.splitInterp = function (s) {
    var parts = [];
    var buf = "";
    var i = 0;
    while (i < s.length) {
      var ch = s[i];
      if (ch === "\\" && (s[i + 1] === "{" || s[i + 1] === "}")) {
        buf += s[i + 1];
        i += 2;
        continue;
      }
      if (ch === "{") {
        var depth = 1, j = i + 1, inner = "";
        while (j < s.length && depth > 0) {
          var c2 = s[j];
          if (c2 === "{" ) { depth++; inner += c2; j++; continue; }
          if (c2 === "}") { depth--; if (depth === 0) { j++; break; } inner += c2; j++; continue; }
          inner += c2; j++;
        }
        if (depth === 0) {
          /* "{}" 这种空插值当字面量（写代码片段、示例文本时最常碰到） */
          if (inner.replace(/\s/g, "") === "") {
            buf += "{}";
            i = j;
            continue;
          }
          parts.push({ t: 0, text: buf });
          buf = "";
          parts.push({ t: 1, expr: inner });
          i = j;
          continue;
        }
      }
      buf += ch;
      i++;
    }
    parts.push({ t: 0, text: buf });
    return parts;
  };

  Gen.prototype.hasInterp = function (s) {
    var parts = this.splitInterp(s);
    for (var i = 0; i < parts.length; i++) if (parts[i].t === 1) return true;
    return false;
  };

  Gen.prototype.parseSubExpr = function (text) {
    var lx = new Lexer(text);
    var ts = lx.tokenize();
    var ps = new Parser(ts);
    try {
      return ps.parseExpr();
    } catch (e) {
      return null;
    }
  };

  Gen.prototype.genStr = function (n) {
    var v = n.value;
    if (!this.hasInterp(v)) return jsstr(v);
    var parts = this.splitInterp(v);
    var items = [];
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i];
      if (p.t === 0) items.push(jsstr(p.text));
      else {
        var ast = this.parseSubExpr(p.expr);
        if (!ast || typeof ast === "string") items.push(jsstr("{" + p.expr + "}"));
        else items.push(this.expr(ast));
      }
    }
    return "__i.fmt([" + items.join(", ") + "])";
  };

  Gen.prototype.genCall = function (n) {
    var kids = n.kids;
    var callee = kids[0];
    var argl = [];
    if (kids[1] && kids[1].kids) {
      for (var i = 0; i < kids[1].kids.length; i++) argl.push(this.expr(kids[1].kids[i]));
    }
    var as = argl.join(", ");
    if (callee.kind === "member") {
      var b = callee.kids[0], prop = callee.kids[1].name;
      if (b.kind === "id" && b.name === "super") {
        if (prop === "__init__") return "super(" + as + ")";
        return "super." + jsname(prop) + "(" + as + ")";
      }
      if (b.kind === "id" && b.name === "self") return "this." + jsname(prop) + "(" + as + ")";
      return "__i.mcall(" + this.expr(b) + ", " + jsstr(prop) + ", [" + as + "])";
    }
    if (callee.kind === "id") {
      var nm = callee.name;
      if (this.isLocal(nm)) return jsname(nm) + "(" + as + ")";
      if (BUILTINS.indexOf(nm) >= 0) return "__i." + nm + "(" + as + ")";
      if (this.classes[nm]) return "new " + jsname(nm) + "(" + as + ")";
      return jsname(nm) + "(" + as + ")";
    }
    return "(" + this.expr(callee) + ")(" + as + ")";
  };

  Gen.prototype.expr = function (n) {
    if (!n) return "null";
    switch (n.kind) {
      case "id":
        if (this.isLocal(n.name)) return jsname(n.name);
        if (BUILTINS.indexOf(n.name) >= 0) return "__i." + n.name;
        return jsname(n.name);
      case "num": return n.value;
      case "lit": return n.value === "true" ? "true" : n.value === "false" ? "false" : "null";
      case "str": return this.genStr(n);
      case "list": {
        var it = [];
        for (var i = 0; i < n.kids.length; i++) it.push(this.expr(n.kids[i]));
        return "[" + it.join(", ") + "]";
      }
      case "dict": {
        if (!n.kids.length) return "new Map()";
        var ps = [];
        for (var j = 0; j + 1 < n.kids.length; j += 2) {
          ps.push("[" + this.expr(n.kids[j]) + ", " + this.expr(n.kids[j + 1]) + "]");
        }
        return "new Map([" + ps.join(", ") + "])";
      }
      case "group": return "(" + this.expr(n.kids[0]) + ")";
      case "un": {
        if (n.op === "not") return "(!(" + this.expr(n.kids[0]) + "))";
        return "__i.neg(" + this.expr(n.kids[0]) + ")";
      }
      case "bin": return this.bin(n);
      case "member": {
        var b = n.kids[0], prop = n.kids[1].name;
        if (b.kind === "id" && b.name === "self") return "this." + jsname(prop);
        if (b.kind === "id" && b.name === "super") return "super." + jsname(prop);
        return "__i.mget(" + this.expr(b) + ", " + jsstr(prop) + ")";
      }
      case "index": return "__i.idx(" + this.expr(n.kids[0]) + ", " + this.expr(n.kids[1]) + ")";
      case "slice": {
        var sb = this.expr(n.kids[0]);
        var sa = n.kids[1] ? this.expr(n.kids[1]) : "0";
        var sz = n.kids[2] ? this.expr(n.kids[2]) : "null";
        return "__i.slice(" + sb + ", " + sa + ", " + sz + ")";
      }
      case "call": return this.genCall(n);
      case "new": return "new (" + this.expr(n.kids[0]) + ")(" + n.kids[1].kids.map(this.expr, this).join(", ") + ")";
      case "lambda": {
        var ps2 = [];
        for (var k = 0; k < n.kids[0].kids.length; k++) ps2.push(jsname(n.kids[0].kids[k].name));
        this.locals.push(new Set());
        for (var k2 = 0; k2 < n.kids[0].kids.length; k2++) this.declare(n.kids[0].kids[k2].name);
        var ljs = this.expr(n.kids[1]);
        this.locals.pop();
        return "((" + ps2.join(", ") + ") => " + ljs + ")";
      }
      default:
        err("不支持的表达式节点 " + n.kind, n.line);
        return "null";
    }
  };

  Gen.prototype.bin = function (n) {
    var a = this.expr(n.kids[0]), b = this.expr(n.kids[1]), op = n.op;
    var map = { "+": "add", "-": "sub", "*": "mul", "/": "div", "%": "mod",
      "==": "eq", "!=": "ne", "<": "lt", "<=": "le", ">": "gt", ">=": "ge" };
    if (map[op]) return "__i." + map[op] + "(" + a + ", " + b + ")";
    if (op === "and") return "((" + a + ") && (" + b + "))";
    if (op === "or") return "((" + a + ") || (" + b + "))";
    if (op === "in") return "__i.inOp(" + a + ", " + b + ")";
    if (op === "not in") return "(!__i.inOp(" + a + ", " + b + "))";
    err("不认识的运算符 " + op, n.line);
    return "null";
  };

  Gen.prototype.block = function (b, lv) {
    var p = pad(lv), s = O + "\n";
    var kids = (b && b.kids) || [];
    if (!kids.length) s += p + "  ;\n";
    for (var i = 0; i < kids.length; i++) s += this.stmt(kids[i], lv + 1) + "\n";
    s += p + C;
    return s;
  };

  Gen.prototype.assign = function (n, lv) {
    var p = pad(lv), tgt = n.kids[0], val = n.kids[1], op = n.op || "=";
    if (op === "=") {
      if (tgt.kind === "id") return p + jsname(tgt.name) + " = " + this.expr(val) + ";";
      if (tgt.kind === "index") return p + "__i.setIdx(" + this.expr(tgt.kids[0]) + ", " + this.expr(tgt.kids[1]) + ", " + this.expr(val) + ");";
      if (tgt.kind === "member") {
        var b = tgt.kids[0], prop = tgt.kids[1].name;
        if (b.kind === "id" && b.name === "self") return p + "this." + jsname(prop) + " = " + this.expr(val) + ";";
        return p + "__i.setIdx(" + this.expr(b) + ", " + jsstr(prop) + ", " + this.expr(val) + ");";
      }
      return p + "/* 不支持的赋值目标 */;";
    }
    var f = { "+=": "add", "-=": "sub", "*=": "mul", "/=": "div", "%=": "mod" }[op] || "add";
    if (tgt.kind === "id") {
      var nm = jsname(tgt.name);
      return p + nm + " = __i." + f + "(" + nm + ", " + this.expr(val) + ");";
    }
    if (tgt.kind === "index") {
      var o = this.expr(tgt.kids[0]), k = this.expr(tgt.kids[1]);
      return p + "__i.setIdx(" + o + ", " + k + ", __i." + f + "(__i.idx(" + o + ", " + k + "), " + this.expr(val) + "));";
    }
    return p + "/* 不支持的复合赋值 */;";
  };

  Gen.prototype.stmtRaw = function (n, lv) {
    if (!n) return "";
    var p = pad(lv), k = n.kind, kids = n.kids || [];
    switch (k) {
      case "var": {
        if (!kids.length) { this.declare(n.name); return p + "let " + jsname(n.name) + ";"; }
        var vjs = this.expr(kids[0]);
        this.declare(n.name);
        return p + "let " + jsname(n.name) + " = " + vjs + ";";
      }
      case "assign": return this.assign(n, lv);
      case "expr_stmt": return p + this.expr(kids[0]) + ";";
      case "if": {
        var s = p + "if (" + this.expr(kids[0]) + ") " + this.block(kids[1], lv);
        for (var i = 2; i < kids.length; i++) {
          var c = kids[i];
          if (c.kind === "elif") s += " else if (" + this.expr(c.kids[0]) + ") " + this.block(c.kids[1], lv);
          else if (c.kind === "else") s += " else " + this.block(c.kids[0], lv);
        }
        return s;
      }
      case "while": return p + "while (" + this.expr(kids[0]) + ") " + this.block(kids[1], lv);
      case "for": {
        var vn = kids[0].kind === "id" ? jsname(kids[0].name) : "it";
        var itjs = this.expr(kids[1]);
        if (kids[0].kind === "id") this.declare(kids[0].name);
        return p + "for (let " + vn + " of __i.iter(" + itjs + ")) " + this.block(kids[2], lv);
      }
      case "def": return this.def(n, lv);
      case "class": return this.klass(n, lv);
      case "exception": {
        var nm = jsname(n.name);
        return p + "class " + nm + " extends Error " + O + "\n" +
          p + "  constructor(msg) " + O + "\n" +
          p + "    super(msg === undefined ? " + jsstr(n.name) + " : String(__i.show(msg, true)));\n" +
          p + "    this.msg = msg === undefined ? " + jsstr(n.name) + " : __i.show(msg, true);\n" +
          p + "    this.kind = " + jsstr(n.name) + ";\n" +
          p + "  " + C + "\n" + p + C;
      }
      case "enum": {
        var items = [];
        var names = (kids[0] && kids[0].kids) || [];
        for (var e = 0; e < names.length; e++) items.push(jsname(names[e].name) + ": " + e);
        return p + "const " + jsname(n.name) + " = " + O + items.join(", ") + C + ";";
      }
      case "try": {
        var s2 = p + "try " + this.block(kids[0], lv) + " ";
        var cat = null, fin = null;
        for (var t = 1; t < kids.length; t++) {
          if (kids[t].kind === "catch") cat = kids[t];
          if (kids[t].kind === "finally") fin = kids[t];
        }
        if (cat) {
          var tn = cat.kids[0].name, vn2 = jsname(cat.kids[1].name);
          this.declare(cat.kids[1].name);
          s2 += "catch (__err) " + O + "\n";
          s2 += p + "  if (__err && (__err.kind === " + jsstr(tn) + " || __err instanceof " + jsname(tn) + ")) " + O + "\n";
          s2 += p + "    let " + vn2 + " = __err;\n";
          var cb = cat.kids[2].kids || [];
          for (var ci = 0; ci < cb.length; ci++) s2 += this.stmt(cb[ci], lv + 2) + "\n";
          s2 += p + "  " + C + " else " + O + "\n";
          s2 += p + "    throw __err;\n";
          s2 += p + "  " + C + "\n" + p + C;
        }
        if (fin) s2 += " finally " + this.block(fin.kids[0], lv);
        return s2;
      }
      case "match": {
        var s3 = p + O + "\n" + p + "  const __m = " + this.expr(kids[0]) + ";\n";
        var first = true;
        for (var m = 1; m < kids.length; m++) {
          var cc = kids[m];
          if (cc.kind === "case") {
            s3 += (first ? p + "  if (" : " else if (") + "__i.eq(__m, " + this.expr(cc.kids[0]) + ")) " + this.block(cc.kids[1], lv + 1);
            first = false;
          } else if (cc.kind === "default") {
            s3 += (first ? p + "  " : " else ") + this.block(cc.kids[0], lv + 1);
          }
        }
        s3 += "\n" + p + C;
        return s3;
      }
      case "return": return kids.length ? p + "return " + this.expr(kids[0]) + ";" : p + "return;";
      case "raise": return p + "throw " + this.expr(kids[0]) + ";";
      case "break": return p + "break;";
      case "continue": return p + "continue;";
      case "pass": return p + ";";
      case "import": return p + "/* import " + (n.name || "") + "（单包内已合并） */";
      case "export": return "";
      case "interface": return p + "/* interface " + n.name + "（浏览器里不需要） */";
      case "block": return this.block(n, lv);
      case "program": {
        var out = "";
        for (var pi = 0; pi < kids.length; pi++) out += this.stmt(kids[pi], lv) + "\n";
        return out;
      }
      default:
        err("语句节点 " + k + " 还不支持", n.line);
        return p + "/* 未支持：" + k + " */";
    }
  };

  /* 每条语句前面埋一个 /*@L行号*\/ 标记：浏览器里报错时能把 JS 行号翻译回 Impor 行号 */
  Gen.prototype.stmt = function (n, lv) {
    var s = this.stmtRaw(n, lv);
    if (n && n.line && s) {
      var tag = "/*@L" + n.line + "*/";
      if (s.indexOf(tag) === -1) {
        var p = pad(lv);
        if (s.indexOf(p) === 0) s = p + tag + s.slice(p.length);
        else s = tag + s;
      }
    }
    return s;
  };

  Gen.prototype.def = function (n, lv) {
    var p = pad(lv);
    var params = n.kids[0].kids || [];
    var body = n.kids[1];
    var inClass = this.inClass;
    var ps = [];
    var start = 0;
    if (inClass && params.length && params[0].name === "self") start = 1;
    for (var i = start; i < params.length; i++) ps.push(jsname(params[i].name));
    var head;
    if (inClass && n.name === "__init__") head = "constructor(" + ps.join(", ") + ") ";
    else if (inClass) head = jsname(n.name) + "(" + ps.join(", ") + ") ";
    else head = "function " + jsname(n.name) + "(" + ps.join(", ") + ") ";
    this.locals.push(new Set());
    for (var j = start; j < params.length; j++) this.declare(params[j].name);
    var out = p + head + this.block(body, lv);
    this.locals.pop();
    return out;
  };

  Gen.prototype.klass = function (n, lv) {
    var p = pad(lv);
    var base = "", body = null;
    for (var i = 0; i < n.kids.length; i++) {
      if (n.kids[i].kind === "id") base = n.kids[i].name;
      if (n.kids[i].kind === "block") body = n.kids[i];
    }
    if (!body) body = { kind: "block", kids: [] };
    var head = "class " + jsname(n.name) + (base ? " extends " + jsname(base) : "") + " ";
    var prev = this.inClass;
    this.inClass = true;
    var s = p + head + this.block(body, lv);
    this.inClass = prev;
    return s;
  };

  function collectClasses(node, acc) {
    if (!node) return acc;
    if (node.kind === "class" || node.kind === "exception") acc[node.name] = true;
    var kids = node.kids || [];
    for (var i = 0; i < kids.length; i++) collectClasses(kids[i], acc);
    return acc;
  }

  /* ======================= 对外接口 ======================= */

  function compile(src, opts) {
    opts = opts || {};
    ERRORS = [];
    var lx = new Lexer(src);
    var tokens = lx.tokenize();
    var ps = new Parser(tokens);
    var ast = ps.parseProgram();
    var classes = collectClasses(ast, {});
    var gen = new Gen(classes);
    gen.inClass = false;
    var body = "";
    for (var i = 0; i < ast.kids.length; i++) body += gen.stmt(ast.kids[i], 1) + "\n";
    var head = '"use strict";\n(function () {\n  const __i = globalThis.__i;\n';
    var tail = "})();\n";
    var js = head + body + tail;
    var map = [];
    var ls = js.split("\n");
    for (var mi = 0; mi < ls.length; mi++) {
      var mm = /\/\*@L(\d+)\*\//.exec(ls[mi]);
      if (mm) map.push({ g: mi + 1, s: parseInt(mm[1], 10) });
    }
    return {
      js: js,
      ast: ast,
      errors: ERRORS.slice(),
      map: map
    };
  }

  var api = { compile: compile, Lexer: Lexer, Parser: Parser, Gen: Gen };
  global.ImporCompiler = api;
  if (typeof module !== "undefined" && module.exports) module.exports = api;
})(typeof globalThis !== "undefined" ? globalThis : this);
