/* audit.js —— Impor 审计层（浏览器 + Node 通用）
 *
 * 定位：AI 写出来的逻辑不可信。它语法可能对、能跑通一次，但边界条件是猜的。
 * 这一层把「跑一遍」升级成「跑一遍 + 结构化诊断」：
 *   每条诊断都带 code / line / message / why / fix / doc 六个字段，
 *   宿主（编辑器、CI、agent）读 JSON 就能判断该不该放行。
 *
 * 用法：
 *   const audit = require('./audit.js')            // Node
 *   audit.analyze(source)                          // → {ok, diagnostics, output}
 *   window.ImporAudit.analyze(source)              // 浏览器
 */
(function (root) {
  'use strict';

  var engine = root.ImporRun || (typeof require === 'function' ? require('./impor.js') : null);

  // 引擎内建函数（与 impor.js 的 BUILTINS 保持一致）
  var BUILTINS = ['print', 'println', 'len', 'range'];
  var KEYWORDS = ['var', 'set', 'def', 'return', 'if', 'elif', 'else', 'while', 'for', 'in',
    'break', 'continue', 'true', 'false', 'null', 'and', 'or', 'not', 'import'];

  // 诊断字典：code → 为什么 / 怎么改 / 依据
  var BOOK = {
    UNRESOLVED_NAME: {
      level: 'error',
      why: '这个名字在本行之前没有被定义。静态扫描就能发现——即使这一行因为条件不成立从来没被执行到，代码里也埋着一颗雷。',
      fix: '在前面用 var 定义它；如果是拼错了，改成下面建议的名字。',
      doc: 'Impor 是词法作用域：变量必须先 var 才能读写，函数体内的参数是唯一例外。'
    },
    ARITY: {
      level: 'error',
      why: '函数声明了几个参数，调用时就必须给几个。AI 最常见的错误是「看着像 Python」就少传一个默认参数。',
      fix: '按函数定义补齐参数；如果确实想允许省略，在函数体开头用 if 判断参数是不是 null。',
      doc: 'Impor 的 def 不支持默认参数值，参数个数是硬契约。'
    },
    DIV_ZERO: {
      level: 'error',
      why: '除数是运行时才算出来的，静态看不出来。这类错误在小样本上永远不触发，一上真实数据就崩。',
      fix: '除之前先判断：if 除数 == 0 就走兜底分支，或者直接把这一项跳过。',
      doc: '整数除和取模都要求除数非零，否则抛 ImporError。'
    },
    INDEX_RANGE: {
      level: 'error',
      why: '下标越界：访问的位置超过了列表长度。循环边界写成 <= 时最常出现。',
      fix: '循环条件改成 < len(列表)；或者访问前判断下标是否合法。',
      doc: 'Impor 列表下标合法范围是 0 .. len-1，负数下标不支持。'
    },
    INDENT: {
      level: 'error',
      why: '缩进就是语法结构。同一层的语句必须对齐，混用 Tab 和空格会让块层级完全变样。',
      fix: '把这一行改成和它上一行相同的缩进宽度（统一用 4 个空格最稳）。',
      doc: 'Impor 用缩进划分代码块，同一块内缩进宽度必须一致。'
    },
    INFINITE_LOOP: {
      level: 'error',
      why: '执行步数超过了上限，说明循环变量没有朝着退出条件走——最常见的写法错误是在循环体里忘了自增。',
      fix: '检查循环体里是否有让条件最终为假的那一句（通常是 i = i + 1），或者加一个硬上限计数器并 break。',
      doc: '浏览器内执行器有 500 万步上限，原生 imp.exe 用 --max-steps 控制同样的保护。'
    },
    TYPE_OP: {
      level: 'error',
      why: '算术运算符两边必须是数字。AI 从别处抄来的代码经常把字符串和数字混在一起算。',
      fix: '先把字符串转成数字再算，或者确认两边都是数字。',
      doc: 'Impor 不做隐式字符串到数字的转换。'
    },
    CALL_NOT_FN: {
      level: 'error',
      why: '被调用的那个名字不是函数——通常是变量和函数重名，或者把值当成了函数。',
      fix: '确认这个名字指向的是 def 定义的函数，而不是同名变量。',
      doc: '只有 def 定义的函数和 3 个内建函数可以被调用。'
    },
    MEMBER_MISSING: {
      level: 'error',
      why: '这个值上没有这个成员。字典取键要用 []，不是 . 语法。',
      fix: '字典取值改成 字典["键"]；列表用下标。',
      doc: 'Impor 的 . 只用于访问对象的固定成员，字典键走下标。'
    },
    WHILE_TRUE: {
      level: 'warn',
      why: 'while true 自己没有退出条件，只能靠循环体里的 break 或 return 结束。审计会把它标出来，提醒读代码的人确认那句 break 真的会执行到。',
      fix: '确认循环体里每个分支最终都能走到 break；或者改用带条件的 while。',
      doc: '这是警告不是错误：写法合法，但它是死循环风险最高的形状。'
    }
  };

  function diag(code, line, message, extra) {
    var b = BOOK[code] || {};
    var d = {
      level: b.level || 'error',
      code: code,
      line: line || 0,
      message: message || '',
      why: b.why || '',
      fix: (extra && extra.fix) || b.fix || '',
      doc: b.doc || ''
    };
    return d;
  }

  // ---------- 静态扫描：把「定义过的名字」和「用到的名字」分开 ----------
  function staticScan(source) {
    var toks = null;
    try { toks = engine.tokenize(source); } catch (e) { return null; }
    var defined = Object.create(null);
    var used = [];
    var mode = null; // 'var' | 'for' | 'defName' | 'awaitParen' | 'params'

    for (var i = 0; i < toks.length; i++) {
      var tk = toks[i];
      var prev = toks[i - 1] || {};
      var next = toks[i + 1] || {};

      if (tk.t === 'KW' && (tk.v === 'var' || tk.v === 'for')) { mode = tk.v; continue; }
      if (tk.t === 'KW' && tk.v === 'def') { mode = 'defName'; continue; }

      if (tk.t === 'OP' && tk.v === '(' && mode === 'awaitParen') { mode = 'params'; continue; }
      if (tk.t === 'OP' && tk.v === ')' && mode === 'params') { mode = null; continue; }

      if (tk.t === 'NAME') {
        if (mode === 'var' || mode === 'for') { defined[tk.v] = tk.line; mode = null; continue; }
        if (mode === 'defName') { defined[tk.v] = tk.line; mode = 'awaitParen'; continue; }
        if (mode === 'params') { defined[tk.v] = tk.line; continue; }
        if (prev.t === 'OP' && (prev.v === '.' || prev.v === ':')) continue; // 成员名、字典键
        if (next.t === 'OP' && next.v === ':') continue;                     // 字典键
        if (BUILTINS.indexOf(tk.v) >= 0) continue;
        used.push({ name: tk.v, line: tk.line });
      }
    }

    // 函数名本身在 def 行之后也算已定义；递归调用需要它
    var out = [];
    var reported = Object.create(null);
    for (var u = 0; u < used.length; u++) {
      var it = used[u];
      if (defined[it.name]) continue;
      if (reported[it.name + ':' + it.line]) continue;
      reported[it.name + ':' + it.line] = 1;
      var near = closest(it.name, defined);
      var fix = near ? '最可能是拼错了，改成 “' + near + '”（第 ' + defined[near] + ' 行定义过）。'
                     : '在前面加一句 var ' + it.name + ' = ...；如果它是函数，检查 def 的名字是不是写错了。';
      out.push(diag('UNRESOLVED_NAME', it.line, '变量 “' + it.name + '” 没有定义', { fix: fix }));
    }
    return { defined: defined, diagnostics: out };
  }

  function closest(name, pool) {
    var best = null, bestD = 3;
    Object.keys(pool).forEach(function (k) {
      var d = lev(name, k);
      if (d < bestD) { bestD = d; best = k; }
    });
    return best;
  }

  function lev(a, b) {
    if (a === b) return 0;
    var m = a.length, n = b.length, prev = [], cur = [], i, j;
    for (j = 0; j <= n; j++) prev[j] = j;
    for (i = 1; i <= m; i++) {
      cur[0] = i;
      for (j = 1; j <= n; j++) {
        cur[j] = Math.min(prev[j] + 1, cur[j - 1] + 1,
          prev[j - 1] + (a[i - 1] === b[j - 1] ? 0 : 1));
      }
      prev = cur.slice();
    }
    return prev[n];
  }

  // ---------- 运行时错误 → 诊断 code ----------
  function classify(message) {
    if (/个参数/.test(message)) return 'ARITY';
    if (/除以 0|对 0 取模/.test(message)) return 'DIV_ZERO';
    if (/越界/.test(message)) return 'INDEX_RANGE';
    if (/缩进不一致/.test(message)) return 'INDENT';
    if (/执行步数超过/.test(message)) return 'INFINITE_LOOP';
    if (/两边要是数字/.test(message)) return 'TYPE_OP';
    if (/不是函数/.test(message)) return 'CALL_NOT_FN';
    if (/没有成员/.test(message)) return 'MEMBER_MISSING';
    return 'RUNTIME';
  }

  function analyze(source) {
    var src = String(source == null ? '' : source);
    var diagnostics = [];
    var staticInfo = staticScan(src);

    // 静态发现优先：它不依赖这一行有没有被执行到
    if (staticInfo) diagnostics = diagnostics.concat(staticInfo.diagnostics);

    // 形状级风险：while true
    var lines = src.split('\n');
    for (var i = 0; i < lines.length; i++) {
      if (/^\s*while\s+true\s*$/.test(lines[i])) {
        diagnostics.push(diag('WHILE_TRUE', i + 1, 'while true：没有写退出条件'));
      }
    }

    var res = engine.run(src);
    var output = res.output || '';

    if (res.error) {
      var code = classify(res.error.message);
      // 静态已经报过同一行，就不再重复报运行时
      var dup = diagnostics.some(function (d) {
        return d.code === 'UNRESOLVED_NAME' && d.line === res.error.line;
      });
      if (!dup) {
        var fix = BOOK[code] ? BOOK[code].fix : '看这一行的上下文：把当时的变量值打印出来再判断。';
        diagnostics.push(diag(code === 'RUNTIME' ? 'RUNTIME' : code, res.error.line,
          res.error.message, { fix: fix }));
      }
    }

    var hasError = diagnostics.some(function (d) { return d.level === 'error'; });
    return {
      tool: 'impor-audit',
      version: '5.17',
      ok: !hasError,
      diagnostics: diagnostics,
      output: output,
      ran: !res.error
    };
  }

  var api = { analyze: analyze, version: '5.17' };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  root.ImporAudit = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
