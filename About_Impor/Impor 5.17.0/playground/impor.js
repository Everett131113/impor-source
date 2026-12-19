/*
 * impor.js —— 浏览器里的 Impor (I++) 解释器（子集）
 *
 * 为什么是解释器而不是编译器：Impor 的 wasm 后端目前只存在于 Python 版实现里，
 * C 核心还没有。为了让 playground 能“改代码就运行”，这里是按 5.17 规格
 * 重新实现的一个 JavaScript 解释器，语义对齐官方原生实现的这些部分：
 *   var / set / def / return / if / else / while / for…in range() / break / continue
 *   整数、浮点、字符串、布尔、列表、字典、print、len 以及常见内建
 * 它不冒充编译器，也不宣称与 C 后端逐位一致；正式产物请用 impor_native.exe。
 *
 * 用法：
 *   ImporRun.run(source) -> { output: "…", error: null } 或 { output:"…", error:{line,message} }
 */
(function (root) {
  'use strict';

  /* ---------------- 词法 ---------------- */

  const KEYWORDS = new Set([
    'var', 'set', 'def', 'return', 'if', 'elif', 'else', 'while', 'for', 'in',
    'break', 'continue', 'true', 'false', 'null', 'and', 'or', 'not', 'import'
  ]);

  const OPS = ['==', '!=', '<=', '>=', '+=', '-=', '*=', '/=', '=', '<', '>', '+', '-', '*', '/', '%',
    '(', ')', '[', ']', '{', '}', ',', ':', '.', '!'];

  class ImporError extends Error {
    constructor(message, line) { super(message); this.name = 'ImporError'; this.line = line; }
  }

  function tokenize(src) {
    const lines = String(src).replace(/\r\n?/g, '\n').split('\n');
    const toks = [];
    const indents = [0];

    for (let li = 0; li < lines.length; li++) {
      const rawLine = lines[li];
      const lineNo = li + 1;

      // 去掉注释（字符串内部的 // 不算）
      let line = '';
      let inStr = null;
      for (let i = 0; i < rawLine.length; i++) {
        const c = rawLine[i];
        if (inStr) {
          line += c;
          if (c === '\\') { line += rawLine[++i] || ''; continue; }
          if (c === inStr) inStr = null;
          continue;
        }
        if (c === '"' || c === "'") { inStr = c; line += c; continue; }
        if (c === '/' && rawLine[i + 1] === '/') break;
        line += c;
      }
      if (!line.trim()) continue;

      // 缩进
      const m = line.match(/^[ \t]*/)[0];
      let width = 0;
      for (const ch of m) width += (ch === '\t' ? 4 : 1);
      if (width > indents[indents.length - 1]) {
        indents.push(width); toks.push({ t: 'INDENT', line: lineNo });
      } else {
        while (width < indents[indents.length - 1]) {
          indents.pop(); toks.push({ t: 'DEDENT', line: lineNo });
        }
        if (width !== indents[indents.length - 1]) {
          throw new ImporError('缩进不一致（这一行和第 ' + lineNo + ' 行的空格数对不上）', lineNo);
        }
      }

      // 切词
      const body = line.slice(m.length);
      let i = 0;
      while (i < body.length) {
        const c = body[i];
        if (c === ' ' || c === '\t') { i++; continue; }

        if (c === '"' || c === "'") {
          const quote = c; let j = i + 1; let out = '';
          while (j < body.length) {
            const d = body[j];
            if (d === '\\') {
              const e = body[j + 1];
              out += e === 'n' ? '\n' : e === 't' ? '\t' : e === 'r' ? '\r'
                : e === '\\' ? '\\' : e === '"' ? '"' : e === "'" ? "'" : e;
              j += 2; continue;
            }
            if (d === quote) break;
            out += d; j++;
          }
          if (j >= body.length) throw new ImporError('字符串没有闭合', lineNo);
          toks.push({ t: 'STR', v: out, line: lineNo });
          i = j + 1; continue;
        }

        if (/[0-9]/.test(c)) {
          let j = i; let isFloat = false;
          while (j < body.length && /[0-9]/.test(body[j])) j++;
          if (body[j] === '.' && /[0-9]/.test(body[j + 1] || '')) {
            isFloat = true; j++;
            while (j < body.length && /[0-9]/.test(body[j])) j++;
          }
          toks.push({ t: 'NUM', v: parseFloat(body.slice(i, j)), isFloat, line: lineNo });
          i = j; continue;
        }

        if (/[A-Za-z_\u4e00-\u9fff]/.test(c)) {
          let j = i;
          while (j < body.length && /[A-Za-z0-9_\u4e00-\u9fff]/.test(body[j])) j++;
          const word = body.slice(i, j);
          toks.push({ t: KEYWORDS.has(word) ? 'KW' : 'NAME', v: word, line: lineNo });
          i = j; continue;
        }

        let matched = null;
        for (const op of OPS) { if (body.startsWith(op, i)) { matched = op; break; } }
        if (!matched) throw new ImporError('看不懂的符号 “' + c + '”', lineNo);
        toks.push({ t: 'OP', v: matched, line: lineNo });
        i += matched.length;
      }
      toks.push({ t: 'NEWLINE', line: lineNo });
    }

    while (indents.length > 1) { indents.pop(); toks.push({ t: 'DEDENT', line: lines.length }); }
    toks.push({ t: 'EOF', line: lines.length });
    return toks;
  }

  /* ---------------- 语法 ---------------- */

  class Parser {
    constructor(toks) { this.toks = toks; this.i = 0; }

    peek(o = 0) { return this.toks[this.i + o] || { t: 'EOF' }; }
    next() { return this.toks[this.i++]; }
    is(t, v) { const k = this.peek(); return k.t === t && (v === undefined || k.v === v); }
    eat(t, v) {
      if (this.is(t, v)) return this.next();
      const k = this.peek();
      throw new ImporError('这里应该是 ' + (v || t) + '，实际是 “' + (k.v !== undefined ? k.v : k.t) + '”', k.line);
    }
    skipNewlines() { while (this.is('NEWLINE')) this.next(); }

    parseProgram() {
      const body = [];
      this.skipNewlines();
      while (!this.is('EOF')) {
        body.push(this.parseStatement());
        this.skipNewlines();
      }
      return { type: 'Program', body };
    }

    parseBlock() {
      this.skipNewlines();
      this.eat('INDENT');
      const body = [];
      this.skipNewlines();
      while (!this.is('DEDENT') && !this.is('EOF')) {
        body.push(this.parseStatement());
        this.skipNewlines();
      }
      if (this.is('DEDENT')) this.next();
      return body;
    }

    parseStatement() {
      const k = this.peek();
      if (k.t === 'KW') {
        switch (k.v) {
          case 'var': return this.parseVar();
          case 'set': return this.parseSet();
          case 'def': return this.parseDef();
          case 'return': return this.parseReturn();
          case 'if': return this.parseIf();
          case 'while': return this.parseWhile();
          case 'for': return this.parseFor();
          case 'break': { this.next(); this.endStatement(); return { type: 'Break', line: k.line }; }
          case 'continue': { this.next(); this.endStatement(); return { type: 'Continue', line: k.line }; }
          default: break;
        }
      }
      const expr = this.parseExpression();
      // 允许 x = 1 直接赋值（规格里要写 set，这里放宽一点）
      if (this.is('OP', '=')) {
        this.next();
        const value = this.parseExpression();
        this.endStatement();
        return { type: 'Assign', target: expr, value, line: k.line };
      }
      this.endStatement();
      return { type: 'ExprStmt', expr, line: k.line };
    }

    endStatement() {
      if (this.is('NEWLINE')) { this.next(); return; }
      if (this.is('EOF') || this.is('DEDENT')) return;
      const k = this.peek();
      throw new ImporError('这一行多了东西：“' + (k.v !== undefined ? k.v : k.t) + '”', k.line);
    }

    parseVar() {
      const line = this.next().line;
      const name = this.eat('NAME').v;
      let init = null;
      if (this.is('OP', '=')) { this.next(); init = this.parseExpression(); }
      this.endStatement();
      return { type: 'Var', name, init, line };
    }

    parseSet() {
      const line = this.next().line;
      const target = this.parsePostfix(this.parsePrimary());
      let op = '=';
      if (this.is('OP')) {
        const v = this.peek().v;
        if (v === '=' || v === '+=' || v === '-=' || v === '*=' || v === '/=') { op = v; this.next(); }
      }
      const value = this.parseExpression();
      this.endStatement();
      return { type: 'Set', target, op, value, line };
    }

    parseDef() {
      const line = this.next().line;
      const name = this.eat('NAME').v;
      this.eat('OP', '(');
      const params = [];
      if (!this.is('OP', ')')) {
        for (;;) {
          params.push(this.eat('NAME').v);
          if (this.is('OP', ',')) { this.next(); continue; }
          break;
        }
      }
      this.eat('OP', ')');
      this.skipNewlines();
      const body = this.parseBlock();
      return { type: 'Def', name, params, body, line };
    }

    parseReturn() {
      const line = this.next().line;
      let value = null;
      if (!this.is('NEWLINE') && !this.is('DEDENT') && !this.is('EOF')) value = this.parseExpression();
      this.endStatement();
      return { type: 'Return', value, line };
    }

    parseIf() {
      const line = this.next().line;
      const cond = this.parseExpression();
      this.skipNewlines();
      const then = this.parseBlock();
      let otherwise = null;
      this.skipNewlines();
      if (this.is('KW', 'elif')) {
        const save = this.i;
        this.next();
        const sub = this.parseIfAfterKeyword(line);
        otherwise = [sub];
        return { type: 'If', cond, then, otherwise, line };
      }
      if (this.is('KW', 'else')) {
        this.next();
        this.skipNewlines();
        otherwise = this.parseBlock();
      }
      return { type: 'If', cond, then, otherwise, line };
    }

    parseIfAfterKeyword(line) {
      const cond = this.parseExpression();
      this.skipNewlines();
      const then = this.parseBlock();
      let otherwise = null;
      this.skipNewlines();
      if (this.is('KW', 'elif')) { this.next(); otherwise = [this.parseIfAfterKeyword(line)]; }
      else if (this.is('KW', 'else')) { this.next(); this.skipNewlines(); otherwise = this.parseBlock(); }
      return { type: 'If', cond, then, otherwise, line };
    }

    parseWhile() {
      const line = this.next().line;
      const cond = this.parseExpression();
      this.skipNewlines();
      const body = this.parseBlock();
      return { type: 'While', cond, body, line };
    }

    parseFor() {
      const line = this.next().line;
      const name = this.eat('NAME').v;
      this.eat('KW', 'in');
      const iter = this.parseExpression();
      this.skipNewlines();
      const body = this.parseBlock();
      return { type: 'For', name, iter, body, line };
    }

    /* 表达式：or → and → not → 比较 → 加减 → 乘除 → 一元 → 后缀 → 原子 */
    parseExpression() { return this.parseOr(); }

    parseOr() {
      let left = this.parseAnd();
      while (this.is('KW', 'or') || this.is('OP', '||')) {
        const line = this.next().line;
        left = { type: 'Logical', op: 'or', left, right: this.parseAnd(), line };
      }
      return left;
    }

    parseAnd() {
      let left = this.parseNot();
      while (this.is('KW', 'and') || this.is('OP', '&&')) {
        const line = this.next().line;
        left = { type: 'Logical', op: 'and', left, right: this.parseNot(), line };
      }
      return left;
    }

    parseNot() {
      if (this.is('KW', 'not') || this.is('OP', '!')) {
        const line = this.next().line;
        return { type: 'Unary', op: 'not', arg: this.parseNot(), line };
      }
      return this.parseComparison();
    }

    parseComparison() {
      let left = this.parseAdditive();
      for (;;) {
        const k = this.peek();
        if (k.t === 'OP' && ['==', '!=', '<', '<=', '>', '>='].includes(k.v)) {
          this.next();
          left = { type: 'Binary', op: k.v, left, right: this.parseAdditive(), line: k.line };
        } else return left;
      }
    }

    parseAdditive() {
      let left = this.parseMultiplicative();
      for (;;) {
        const k = this.peek();
        if (k.t === 'OP' && (k.v === '+' || k.v === '-')) {
          this.next();
          left = { type: 'Binary', op: k.v, left, right: this.parseMultiplicative(), line: k.line };
        } else return left;
      }
    }

    parseMultiplicative() {
      let left = this.parseUnary();
      for (;;) {
        const k = this.peek();
        if (k.t === 'OP' && (k.v === '*' || k.v === '/' || k.v === '%')) {
          this.next();
          left = { type: 'Binary', op: k.v, left, right: this.parseUnary(), line: k.line };
        } else return left;
      }
    }

    parseUnary() {
      if (this.is('OP', '-')) { const line = this.next().line; return { type: 'Unary', op: '-', arg: this.parseUnary(), line }; }
      return this.parsePostfix(this.parsePrimary());
    }

    parsePostfix(node) {
      for (;;) {
        if (this.is('OP', '(')) {
          const line = this.next().line;
          const args = [];
          if (!this.is('OP', ')')) {
            for (;;) {
              args.push(this.parseExpression());
              if (this.is('OP', ',')) { this.next(); continue; }
              break;
            }
          }
          this.eat('OP', ')');
          node = { type: 'Call', callee: node, args, line };
        } else if (this.is('OP', '[')) {
          const line = this.next().line;
          const index = this.parseExpression();
          this.eat('OP', ']');
          node = { type: 'Index', object: node, index, line };
        } else if (this.is('OP', '.')) {
          this.next();
          const name = this.eat('NAME').v;
          node = { type: 'Member', object: node, name };
        } else return node;
      }
    }

    parsePrimary() {
      const k = this.peek();
      if (k.t === 'NUM') { this.next(); return { type: 'Literal', value: k.v, isFloat: k.isFloat, line: k.line }; }
      if (k.t === 'STR') { this.next(); return { type: 'Literal', value: k.v, isFloat: false, line: k.line }; }
      if (k.t === 'KW' && (k.v === 'true' || k.v === 'false')) { this.next(); return { type: 'Literal', value: k.v === 'true', line: k.line }; }
      if (k.t === 'KW' && k.v === 'null') { this.next(); return { type: 'Literal', value: null, line: k.line }; }
      if (k.t === 'NAME') { this.next(); return { type: 'Name', name: k.v, line: k.line }; }
      if (k.t === 'OP' && k.v === '(') { this.next(); const e = this.parseExpression(); this.eat('OP', ')'); return e; }
      if (k.t === 'OP' && k.v === '[') {
        this.next();
        const items = [];
        if (!this.is('OP', ']')) {
          for (;;) {
            items.push(this.parseExpression());
            if (this.is('OP', ',')) { this.next(); continue; }
            break;
          }
        }
        this.eat('OP', ']');
        return { type: 'ListLit', items, line: k.line };
      }
      if (k.t === 'OP' && k.v === '{') {
        this.next();
        const pairs = [];
        if (!this.is('OP', '}')) {
          for (;;) {
            const key = this.parseExpression();
            this.eat('OP', ':');
            const value = this.parseExpression();
            pairs.push([key, value]);
            if (this.is('OP', ',')) { this.next(); continue; }
            break;
          }
        }
        this.eat('OP', '}');
        return { type: 'DictLit', pairs, line: k.line };
      }
      throw new ImporError('这里缺一个值（表达式不完整）', k.line);
    }
  }

  /* ---------------- 运行时 ---------------- */

  class Num {
    constructor(v, isFloat) { this.v = v; this.isFloat = !!isFloat || !Number.isInteger(v); }
    static int(v) { return new Num(v, false); }
    static flt(v) { return new Num(v, true); }
  }

  function fmt(n) {
    if (n instanceof Num) {
      if (!n.isFloat) return String(n.v);
      if (Number.isInteger(n.v)) return n.v.toFixed(1);
      let s = String(n.v);
      if (s.includes('e') || s.includes('E')) s = String(Number(n.v.toFixed(12)));
      return s;
    }
    if (typeof n === 'string') return n;
    if (typeof n === 'boolean') return n ? 'true' : 'false';
    if (n === null || n === undefined) return 'null';
    if (Array.isArray(n)) return '[' + n.map(toStr).join(', ') + ']';
    if (n instanceof Map) return '{' + [...n.entries()].map(([k, v]) => toStr(k) + ': ' + toStr(v)).join(', ') + '}';
    if (n && n.__fn) return '<算法 ' + n.name + '>';
    return String(n);
  }
  function toStr(n) { return typeof n === 'string' ? n : fmt(n); }

  class Env {
    constructor(parent) { this.vars = new Map(); this.parent = parent; }
    define(name, v) { this.vars.set(name, v); }
    has(name) {
      if (this.vars.has(name)) return true;
      return this.parent ? this.parent.has(name) : false;
    }
    get(name, line) {
      if (this.vars.has(name)) return this.vars.get(name);
      if (this.parent) return this.parent.get(name, line);
      throw new ImporError('变量 “' + name + '” 没有定义', line);
    }
    set(name, v, line) {
      if (this.vars.has(name)) { this.vars.set(name, v); return; }
      if (this.parent) { this.parent.set(name, v, line); return; }
      this.vars.set(name, v); // 未声明直接赋值：宽松处理
    }
    assignAt(env, name, v) { env.vars.set(name, v); }
  }

  const BUILTINS = {
    print: (args, out) => { out.push(args.map(toStr).join(' ')); return null; },
    println: (args, out) => { out.push(args.map(toStr).join(' ')); return null; },
    len: (args) => {
      const a = args[0];
      if (typeof a === 'string') return Num.int([...a].length);
      if (Array.isArray(a)) return Num.int(a.length);
      if (a instanceof Map) return Num.int(a.size);
      throw new ImporError('len() 只收字符串/列表/字典');
    },
    str: (args) => toStr(args[0]),
    int: (args) => Num.int(a2n(args[0]) | 0),
    float: (args) => Num.flt(a2n(args[0])),
    abs: (args) => { const n = args[0]; return new Num(Math.abs(a2n(n)), n instanceof Num ? n.isFloat : false); },
    min: (args) => args.reduce((a, b) => (a2n(a) <= a2n(b) ? a : b)),
    max: (args) => args.reduce((a, b) => (a2n(a) >= a2n(b) ? a : b)),
    range: (args) => {
      const nums = args.map(a2n);
      let start = 0, stop = nums[0], step = 1;
      if (nums.length >= 2) { start = nums[0]; stop = nums[1]; }
      if (nums.length >= 3) step = nums[2];
      const out = [];
      if (step > 0) for (let i = start; i < stop; i += step) out.push(Num.int(i));
      else for (let i = start; i > stop; i += step) out.push(Num.int(i));
      return out;
    },
    any: (args) => args[0].some(truthy),
    all: (args) => args[0].every(truthy),
    keys: (args) => [...args[0].keys()],
    values: (args) => [...args[0].values()],
    dict: (args) => {
      const m = new Map();
      for (let i = 0; i + 1 < args.length; i += 2) m.set(args[i], args[i + 1]);
      return m;
    }
  };

  function a2n(v) {
    if (v instanceof Num) return v.v;
    if (typeof v === 'number') return v;
    if (typeof v === 'boolean') return v ? 1 : 0;
    const n = Number(v);
    if (Number.isNaN(n)) throw new ImporError('这里需要一个数字');
    return n;
  }
  function truthy(v) {
    if (v instanceof Num) return v.v !== 0;
    if (typeof v === 'boolean') return v;
    if (v === null || v === undefined) return false;
    if (typeof v === 'string') return v.length > 0;
    return true;
  }

  class ReturnSignal { constructor(v) { this.value = v; } }
  class BreakSignal { }
  class ContinueSignal { }

  class Interp {
    constructor() { this.out = []; this.steps = 0; }

    run(program) {
      const env = new Env(null);
      this.execBlock(program.body, env);
    }

    execBlock(stmts, env) {
      for (const s of stmts) this.exec(s, env);
    }

    exec(node, env) {
      if (++this.steps > 5e6) throw new ImporError('执行步数超过 500 万，可能死循环了', node.line);
      switch (node.type) {
        case 'Var': {
          const v = node.init ? this.eval(node.init, env) : null;
          env.define(node.name, v);
          return;
        }
        case 'Set': {
          let v = this.eval(node.value, env);
          if (node.op !== '=') {
            const cur = this.readTarget(node.target, env);
            const op = node.op[0];
            v = this.binop(op, cur, v, node.line);
          }
          this.writeTarget(node.target, v, env, node.line);
          return;
        }
        case 'Assign': {
          const v = this.eval(node.value, env);
          this.writeTarget(node.target, v, env, node.line);
          return;
        }
        case 'ExprStmt': { this.eval(node.expr, env); return; }
        case 'Def': {
          const fn = { __fn: true, name: node.name, params: node.params, body: node.body, closure: env };
          env.define(node.name, fn);
          return;
        }
        case 'Return': {
          throw new ReturnSignal(node.value ? this.eval(node.value, env) : null);
        }
        case 'If': {
          if (truthy(this.eval(node.cond, env))) this.execBlock(node.then, new Env(env));
          else if (node.otherwise) this.execBlock(node.otherwise, new Env(env));
          return;
        }
        case 'While': {
          while (truthy(this.eval(node.cond, env))) {
            try { this.execBlock(node.body, new Env(env)); }
            catch (e) {
              if (e instanceof BreakSignal) break;
              if (e instanceof ContinueSignal) continue;
              throw e;
            }
          }
          return;
        }
        case 'For': {
          const it = this.eval(node.iter, env);
          const items = Array.isArray(it) ? it : (it && it.__iter ? it.__iter : null);
          if (!items) throw new ImporError('for 后面要跟 range() 或列表', node.line);
          for (const item of items) {
            const inner = new Env(env);
            inner.define(node.name, item);
            try { this.execBlock(node.body, inner); }
            catch (e) {
              if (e instanceof BreakSignal) break;
              if (e instanceof ContinueSignal) continue;
              throw e;
            }
          }
          return;
        }
        case 'Break': throw new BreakSignal();
        case 'Continue': throw new ContinueSignal();
        default:
          throw new ImporError('不认识的语句：' + node.type, node.line);
      }
    }

    readTarget(target, env) {
      if (target.type === 'Name') return env.get(target.name, target.line);
      if (target.type === 'Index') {
        const obj = this.eval(target.object, env);
        const idx = this.eval(target.index, env);
        return (obj instanceof Map) ? obj.get(idx) : obj[a2n(idx)];
      }
      if (target.type === 'Member') {
        const obj = this.eval(target.object, env);
        return obj instanceof Map ? obj.get(target.name) : obj[target.name];
      }
      throw new ImporError('这个位置不能赋值', target.line);
    }

    writeTarget(target, v, env, line) {
      if (target.type === 'Name') { env.set(target.name, v, line); return; }
      if (target.type === 'Index') {
        const obj = this.eval(target.object, env);
        const idx = this.eval(target.index, env);
        if (obj instanceof Map) obj.set(idx, v); else obj[a2n(idx)] = v;
        return;
      }
      if (target.type === 'Member') {
        const obj = this.eval(target.object, env);
        if (obj instanceof Map) obj.set(target.name, v); else obj[target.name] = v;
        return;
      }
      throw new ImporError('这个位置不能赋值', line);
    }

    binop(op, l, r, line) {
      const ln = l instanceof Num ? l : null, rn = r instanceof Num ? r : null;
      if (typeof l === 'string' || typeof r === 'string') {
        if (op === '+') return toStr(l) + toStr(r);
        if (op === '==') return toStr(l) === toStr(r);
        if (op === '!=') return toStr(l) !== toStr(r);
      }
      if (!ln || !rn) {
        if (op === '==') return l === r;
        if (op === '!=') return l !== r;
        throw new ImporError('“' + op + '” 两边要是数字', line);
      }
      const isFloat = ln.isFloat || rn.isFloat;
      switch (op) {
        case '+': return new Num(ln.v + rn.v, isFloat);
        case '-': return new Num(ln.v - rn.v, isFloat);
        case '*': return new Num(ln.v * rn.v, isFloat);
        case '/':
          if (rn.v === 0) throw new ImporError('除以 0', line);
          return Num.flt(ln.v / rn.v);
        case '%': {
          if (rn.v === 0) throw new ImporError('对 0 取模', line);
          return new Num(ln.v % rn.v, isFloat);
        }
        case '<': return ln.v < rn.v;
        case '<=': return ln.v <= rn.v;
        case '>': return ln.v > rn.v;
        case '>=': return ln.v >= rn.v;
        case '==': return ln.v === rn.v;
        case '!=': return ln.v !== rn.v;
        default: throw new ImporError('不支持的运算符 ' + op, line);
      }
    }

    eval(node, env) {
      switch (node.type) {
        case 'Literal': return node.isFloat ? Num.flt(node.value)
          : (typeof node.value === 'number' ? Num.int(node.value) : node.value);
        case 'Name': {
          if (env.has(node.name)) return env.get(node.name, node.line);
          if (Object.prototype.hasOwnProperty.call(BUILTINS, node.name)) {
            const name = node.name;
            return { __fn: true, name, native: (args, out) => BUILTINS[name](args, out) };
          }
          throw new ImporError('变量 “' + node.name + '” 没有定义', node.line);
        }
        case 'ListLit': return node.items.map((it) => this.eval(it, env));
        case 'DictLit': {
          const m = new Map();
          for (const [k, v] of node.pairs) m.set(this.eval(k, env), this.eval(v, env));
          return m;
        }
        case 'Unary': {
          if (node.op === 'not') return !truthy(this.eval(node.arg, env));
          const v = this.eval(node.arg, env);
          return new Num(-a2n(v), v instanceof Num ? v.isFloat : false);
        }
        case 'Binary': {
          const l = this.eval(node.left, env);
          const r = this.eval(node.right, env);
          return this.binop(node.op, l, r, node.line);
        }
        case 'Logical': {
          const l = this.eval(node.left, env);
          if (node.op === 'and') return truthy(l) ? this.eval(node.right, env) : l;
          return truthy(l) ? l : this.eval(node.right, env);
        }
        case 'Index': {
          const obj = this.eval(node.object, env);
          const idx = this.eval(node.index, env);
          if (typeof obj === 'string') return [...obj][a2n(idx)] || '';
          if (obj instanceof Map) return obj.get(idx);
          if (Array.isArray(obj)) {
            const i = a2n(idx);
            if (i < 0 || i >= obj.length) throw new ImporError('下标 ' + i + ' 越界（长度 ' + obj.length + '）', node.line);
            return obj[i];
          }
          throw new ImporError('这个值不能取下标', node.line);
        }
        case 'Member': {
          const obj = this.eval(node.object, env);
          if (obj instanceof Map) return obj.get(node.name);
          throw new ImporError('这个值没有成员 “' + node.name + '”', node.line);
        }
        case 'Call': {
          const callee = this.eval(node.callee, env);
          const args = node.args.map((a) => this.eval(a, env));
          if (!callee || !callee.__fn) throw new ImporError('这个值不是函数，不能调用', node.line);
          if (callee.native) return callee.native(args, this.out);
          if (args.length !== callee.params.length) {
            throw new ImporError('“' + callee.name + '” 要 ' + callee.params.length + ' 个参数，给了 ' + args.length + ' 个', node.line);
          }
          const local = new Env(callee.closure);
          callee.params.forEach((p, i) => local.define(p, args[i]));
          try { this.execBlock(callee.body, local); }
          catch (e) { if (e instanceof ReturnSignal) return e.value; throw e; }
          return null;
        }
        default:
          throw new ImporError('不认识的表达式：' + node.type, node.line);
      }
    }
  }

  function run(source) {
    const interp = new Interp();
    try {
      const toks = tokenize(source);
      const ast = new Parser(toks).parseProgram();
      interp.run(ast);
      return { output: interp.out.join('\n'), error: null };
    } catch (e) {
      if (e instanceof ImporError) {
        return { output: interp.out.join('\n'), error: { line: e.line || 0, message: e.message } };
      }
      if (e instanceof ReturnSignal) {
        return { output: interp.out.join('\n'), error: { line: 0, message: 'return 写在了函数外面' } };
      }
      if (e instanceof BreakSignal || e instanceof ContinueSignal) {
        return { output: interp.out.join('\n'), error: { line: 0, message: 'break / continue 写在了循环外面' } };
      }
      return { output: interp.out.join('\n'), error: { line: 0, message: String(e && e.message || e) } };
    }
  }

  const api = { run, tokenize, version: '5.17' };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  root.ImporRun = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
