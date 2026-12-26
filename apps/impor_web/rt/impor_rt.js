/* impor_rt.js — Impor 浏览器运行时（纯 JS，零依赖，无框架）
 * 由 impor_web build 内联进产物页面。命名空间挂在 globalThis.__i。
 *
 * 值映射：none→null  bool→boolean  int/float→number  str→string
 *         list→Array   dict→Map（保序）  class 实例→JS 对象
 */
(function (g) {
  "use strict";

  function ImporError(kind, msg) {
    var e = new Error(msg);
    e.name = kind || "ImporError";
    e.kind = kind;
    e.msg = msg;
    return e;
  }
  function fail(kind, msg) { throw ImporError(kind, msg); }

  function typeName(v) {
    if (v === null || v === undefined) return "none";
    if (typeof v === "boolean") return "bool";
    if (typeof v === "number") return Number.isInteger(v) ? "int" : "float";
    if (typeof v === "string") return "str";
    if (Array.isArray(v)) return "list";
    if (v instanceof Map) return "dict";
    if (typeof v === "function") return "func";
    return (v.constructor && v.constructor.name) || "object";
  }

  /* ---------- 格式化：与 Impor 原生输出口径一致 ---------- */
  function show(v, top) {
    if (v === null || v === undefined) return "None";
    if (v === true) return "True";
    if (v === false) return "False";
    if (typeof v === "number") {
      if (Number.isNaN(v)) return "nan";
      if (!isFinite(v)) return v > 0 ? "inf" : "-inf";
      return String(v);
    }
    if (typeof v === "string") return top ? v : "'" + v + "'";
    if (typeof v === "function") return "<func>";
    if (Array.isArray(v)) {
      var out = [];
      for (var i = 0; i < v.length; i++) out.push(show(v[i], false));
      return "[" + out.join(", ") + "]";
    }
    if (v instanceof Map) {
      var parts = [];
      v.forEach(function (val, key) { parts.push(show(key, false) + ": " + show(val, false)); });
      return "{" + parts.join(", ") + "}";
    }
    if (v && typeof v.__impor_str === "function") return v.__impor_str();
    try { return String(v); } catch (e) { return "<?>"; }
  }

  /* 插值：__fmt(["共 ", n, " 项"]) */
  function fmt(parts) {
    var s = "";
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i];
      s += (typeof p === "string") ? p : show(p, true);
    }
    return s;
  }

  /* ---------- 数值与运算 ---------- */
  function num2(a, b, opname) {
    if (typeof a !== "number" || typeof b !== "number") {
      fail("E1002", "不支持 " + typeName(a) + " " + opname + " " + typeName(b) + "，字符串和数字不隐式转换");
    }
  }
  function add(a, b) {
    if (typeof a === "number" && typeof b === "number") return a + b;
    if (typeof a === "string" && typeof b === "string") return a + b;
    if (Array.isArray(a) && Array.isArray(b)) return a.concat(b);
    if (a instanceof Map && b instanceof Map) { var m = new Map(a); b.forEach(function (v, k) { m.set(k, v); }); return m; }
    return fail("E1002", "不支持 " + typeName(a) + " + " + typeName(b));
  }
  function sub(a, b) { num2(a, b, "-"); return a - b; }
  function mul(a, b) {
    if (typeof a === "string" && typeof b === "number") return a.repeat(b);
    num2(a, b, "*"); return a * b;
  }
  function div(a, b) {
    num2(a, b, "/");
    if (b === 0) fail("E1010", "除数为 0");
    return a / b;
  }
  function idiv(a, b) {
    if (typeof a !== "number" || typeof b !== "number") fail("E1002", "div 只收数字");
    if (b === 0) fail("E1010", "除数为 0");
    return Math.trunc(a / b);
  }
  function mod(a, b) {
    num2(a, b, "%");
    if (b === 0) fail("E1010", "除数为 0");
    return a % b;
  }
  function neg(a) { if (typeof a !== "number") fail("E1002", "取负只收数字"); return -a; }

  function eqv(a, b) {
    if (typeof a === "number" && typeof b === "number") return a === b;
    if (a === b) return true;
    if (Array.isArray(a) && Array.isArray(b)) {
      if (a.length !== b.length) return false;
      for (var i = 0; i < a.length; i++) if (!eqv(a[i], b[i])) return false;
      return true;
    }
    if (a instanceof Map && b instanceof Map) {
      if (a.size !== b.size) return false;
      var ok = true;
      a.forEach(function (v, k) { if (!ok) return; if (!b.has(k) || !eqv(v, b.get(k))) ok = false; });
      return ok;
    }
    return false;
  }
  function cmp(a, b, op) {
    if (typeof a === "number" && typeof b === "number") {
      return op === "<" ? a < b : op === "<=" ? a <= b : op === ">" ? a > b : a >= b;
    }
    if (typeof a === "string" && typeof b === "string") {
      return op === "<" ? a < b : op === "<=" ? a <= b : op === ">" ? a > b : a >= b;
    }
    return fail("E1002", "不支持比较 " + typeName(a) + " " + op + " " + typeName(b));
  }
  function inOp(a, b) {
    if (b instanceof Map) return b.has(a);
    if (Array.isArray(b)) { for (var i = 0; i < b.length; i++) if (eqv(a, b[i])) return true; return false; }
    if (typeof b === "string") return b.indexOf(a) >= 0;
    return fail("E1002", "in 的右边不支持 " + typeName(b));
  }

  /* ---------- 容器 ---------- */
  function idx(o, k) {
    if (o instanceof Map) {
      if (!o.has(k)) fail("E1004", "KeyError: 字典里没有键 " + show(k, true));
      return o.get(k);
    }
    if (Array.isArray(o) || typeof o === "string") {
      var i = k < 0 ? o.length + k : k;
      if (i < 0 || i >= o.length) fail("E1005", "IndexError: 下标 " + k + " 越界（长度 " + o.length + "）");
      return o[i];
    }
    if (o === null || o === undefined) fail("E1006", "对 none 取下标");
    var r = o[k];
    return r === undefined ? null : r;
  }
  function setIdx(o, k, v) {
    if (o instanceof Map) { o.set(k, v); return v; }
    if (Array.isArray(o)) {
      var i = k < 0 ? o.length + k : k;
      if (i < 0 || i >= 100000000) fail("E1005", "下标越界");
      while (o.length < i) o.push(null);
      o[i] = v; return v;
    }
    if (o && typeof o === "object") { o[k] = v; return v; }
    return fail("E1002", "不能给 " + typeName(o) + " 写下标");
  }
  /* 切片 s[a:b]：字符串和 list 都支持，负下标从尾部算，越界自动夹到边界。
     native 后端的字符串按码点，这里按 JS 的 UTF-16 单元——BMP 内的中文一致，
     超出 BMP 的字符（emoji）两端会不同，属于已知差异。 */
  function slice(o, a, b) {
    if (Array.isArray(o) || typeof o === "string") {
      var n = o.length;
      var i = (a === null || a === undefined) ? 0 : (a < 0 ? n + a : a);
      var j = (b === null || b === undefined) ? n : (b < 0 ? n + b : b);
      if (i < 0) i = 0;
      if (j > n) j = n;
      if (j < i) j = i;
      return o.slice(i, j);
    }
    if (o instanceof Map) return fail("E1002", "字典不支持切片");
    if (o === null || o === undefined) return fail("E1006", "对 none 切片");
    return fail("E1002", "切片不支持 " + typeName(o));
  }
  function mget(o, k) {
    if (o === null || o === undefined) fail("E1006", "对 none 取属性 " + k);
    if (o instanceof Map) return o.has(k) ? o.get(k) : null;
    var v = o[k];
    return v === undefined ? null : v;
  }
  function mcall(o, k, args) {
    if (o === null || o === undefined) fail("E1006", "对 none 调用 " + k + "()");
    /* list 的原地方法：native 后端一直支持 a.append(x)（返回 list 本身，可以链式），
       前端运行时 2026-12-20 之前直接报"list 没有方法 append()"。 */
    if (Array.isArray(o)) {
      if (k === "append" || k === "push") { if (args.length) o.push(args[0]); return o; }
      if (k === "pop") return o.length ? o.pop() : fail("E1005", "空 list 不能 pop");
      if (k === "len") return o.length;
    }
    var f = o[k];
    if (typeof f !== "function") fail("E1011", typeName(o) + " 没有方法 " + k + "()");
    return f.apply(o, args);
  }
  /* super.method(...) 在 JS class 里靠原生 super，这里只做兜底 */
  function len(v) {
    if (typeof v === "string" || Array.isArray(v)) return v.length;
    if (v instanceof Map) return v.size;
    if (v === null || v === undefined) fail("E1002", "len(none) 无意义");
    return fail("E1002", "len 不支持 " + typeName(v));
  }

  /* for x in ...：数组原样、字典给键、字符串给字符 */
  function iter(v) {
    if (Array.isArray(v)) return v;
    if (v instanceof Map) { var ks = []; v.forEach(function (_, k) { ks.push(k); }); return ks; }
    if (typeof v === "string") return Array.from(v);
    if (v === null || v === undefined) fail("E1002", "for 不能遍历 none");
    return fail("E1002", "for 不支持遍历 " + typeName(v));
  }
  function truthy(v) { return !(v === null || v === undefined || v === false || v === 0 || v === ""); }

  /* ---------- 内建函数 ---------- */
  var B = {
    print: function () {
      var parts = [];
      for (var i = 0; i < arguments.length; i++) parts.push(show(arguments[i], true));
      var line = parts.join(" ");
      if (g.__impor_out) g.__impor_out(line); else if (g.console) console.log(line);
      return null;
    },
    type: typeName,
    str: function (v) { return show(v, true); },
    to_str: function (v) { return show(v, true); },
    int: function (v) {
      if (typeof v === "number") return Math.trunc(v);
      if (typeof v === "string") { var n = parseFloat(v); if (isNaN(n)) fail("E1002", "int(\"" + v + "\") 不是数字"); return Math.trunc(n); }
      if (typeof v === "boolean") return v ? 1 : 0;
      return fail("E1002", "int 不支持 " + typeName(v));
    },
    num: function (v) {
      if (typeof v === "number") return v;
      if (typeof v === "string") { var n = parseFloat(v); if (isNaN(n)) fail("E1002", "num(\"" + v + "\") 不是数字"); return n; }
      return fail("E1002", "num 不支持 " + typeName(v));
    },
    to_num: function (v) { return B.num(v); },
    len: len,
    abs: function (v) { num2(v, 0, "abs"); return Math.abs(v); },
    div: idiv,
    min: function () { var r = Infinity; for (var i = 0; i < arguments.length; i++) r = Math.min(r, arguments[i]); return r; },
    max: function () { var r = -Infinity; for (var i = 0; i < arguments.length; i++) r = Math.max(r, arguments[i]); return r; },
    round: function (x, n) {
      if (n === undefined) {
        var f = Math.floor(x), d = x - f;
        if (d === 0.5) return f + 1;
        if (d === -0.5) return f;
        return Math.round(x);
      }
      var p = Math.pow(10, n);
      var y = x * p, fy = Math.floor(y), dy = y - fy;
      var r = (dy === 0.5) ? fy + 1 : Math.round(y);
      return r / p;
    },
    floor: function (x) { return Math.floor(x); },
    ceil: function (x) { return Math.ceil(x); },
    clamp: function (x, a, b) { return x < a ? a : x > b ? b : x; },
    sign: function (x) { return x > 0 ? 1 : x < 0 ? -1 : 0; },
    sum_arr: function (xs) { var s = 0; for (var i = 0; i < xs.length; i++) s += xs[i]; return s; },
    max_arr: function (xs) { if (!xs.length) fail("E1002", "max_arr 空表"); var r = xs[0]; for (var i = 1; i < xs.length; i++) if (xs[i] > r) r = xs[i]; return r; },
    min_arr: function (xs) { if (!xs.length) fail("E1002", "min_arr 空表"); var r = xs[0]; for (var i = 1; i < xs.length; i++) if (xs[i] < r) r = xs[i]; return r; },
    pow: function (a, b) { return Math.pow(a, b); },
    sqrt: function (x) { return Math.sqrt(x); },
    chr: function (n) { return String.fromCodePoint(n); },
    ord: function (c) { return c.codePointAt(0); },
    range: function (a, b, step) {
      if (b === undefined) { b = a; a = 0; }
      if (step === undefined) step = 1;
      var out = [];
      if (step === 0) fail("E1002", "range 步长不能是 0");
      if (step > 0) for (var i = a; i < b; i += step) out.push(i);
      else for (var j = a; j > b; j += step) out.push(j);
      return out;
    },
    enumerate: function (xs) {
      var out = [];
      if (xs instanceof Map) { var i = 0; xs.forEach(function (v, k) { out.push([i, k]); i++; }); return out; }
      for (var j = 0; j < xs.length; j++) out.push([j, xs[j]]);
      return out;
    },
    map: function (fn, xs) { var out = []; for (var i = 0; i < xs.length; i++) out.push(fn(xs[i])); return out; },
    filter: function (fn, xs) { var out = []; for (var i = 0; i < xs.length; i++) if (fn(xs[i])) out.push(xs[i]); return out; },
    any: function (xs) {
      if (typeof xs === "function") fail("E1002", "any 只收数组，传函数用 any(map(fn, xs))");
      if (xs instanceof Map) { var r = false; xs.forEach(function (v) { if (v) r = true; }); return r; }
      for (var i = 0; i < xs.length; i++) if (xs[i]) return true;
      return false;
    },
    all: function (xs) {
      if (typeof xs === "function") fail("E1002", "all 只收数组");
      if (xs instanceof Map) { var r = true; xs.forEach(function (v) { if (!v) r = false; }); return r; }
      for (var i = 0; i < xs.length; i++) if (!xs[i]) return false;
      return true;
    },
    list: function () {
      if (arguments.length === 0) return [];
      if (arguments.length === 1 && typeof arguments[0] === "number") {
        var out = []; for (var i = 0; i < arguments[0]; i++) out.push(0); return out;
      }
      return Array.prototype.slice.call(arguments);
    },
    dict: function () {
      var m = new Map();
      if (arguments.length % 2 !== 0) fail("E1002", "dict 参数必须成对");
      for (var i = 0; i < arguments.length; i += 2) m.set(arguments[i], arguments[i + 1]);
      return m;
    },
    arrappend: function (xs, v) { xs.push(v); return null; },
    arrpop: function (xs) { if (!xs.length) fail("E1005", "arrpop 空表"); return xs.pop(); },
    arrfind: function (xs, v) { for (var i = 0; i < xs.length; i++) if (eqv(xs[i], v)) return i; return -1; },
    arrsort: function (xs, desc) {
      xs.sort(function (a, b) { return cmp(a, b, "<") ? -1 : cmp(a, b, ">") ? 1 : 0; });
      if (desc) xs.reverse();
      return null;
    },
    arrcount: function (xs, v) { var c = 0; for (var i = 0; i < xs.length; i++) if (eqv(xs[i], v)) c++; return c; },
    arrrev: function (xs) { xs.reverse(); return null; },
    arrinsert: function (xs, i, v) { xs.splice(i, 0, v); return null; },
    arrremove: function (xs, i) { if (i < 0 || i >= xs.length) fail("E1005", "arrremove 下标越界"); return xs.splice(i, 1)[0]; },
    arrdup: function (xs) { return xs.slice(); },
    strsplit: function (s, sep) { return sep === undefined ? s.split(/\s+/) : s.split(sep); },
    strjoin: function (xs, sep) { sep = sep === undefined ? "" : sep; return xs.join(sep); },
    strreplace: function (s, a, b) { return s.split(a).join(b); },
    strfind: function (s, sub) { return s.indexOf(sub); },
    strcount: function (s, sub) { if (!sub) return 0; return s.split(sub).length - 1; },
    strstart: function (s, p) { return s.startsWith(p); },
    strend: function (s, p) { return s.endsWith(p); },
    strlines: function (s) { return s.split(/\r?\n/); },
    trim: function (s) { return String(s).trim(); },
    upper: function (s) { return String(s).toUpperCase(); },
    lower: function (s) { return String(s).toLowerCase(); },
    strpad: function (s, n, ch) {
      s = String(s); ch = ch === undefined ? " " : String(ch);
      while (s.length < n) s += ch;
      return s;
    },
    strcut: function (s, a, b) { return String(s).slice(a, b === undefined ? undefined : b); },
    json_encode: function (v) {
      function conv(x) {
        if (x instanceof Map) { var o = {}; x.forEach(function (val, key) { o[String(key)] = conv(val); }); return o; }
        if (Array.isArray(x)) return x.map(conv);
        return x;
      }
      return JSON.stringify(conv(v));
    },
    json_decode: function (t) {
      function conv(x) {
        if (Array.isArray(x)) return x.map(conv);
        if (x && typeof x === "object") { var m = new Map(); Object.keys(x).forEach(function (k) { m.set(k, conv(x[k])); }); return m; }
        return x;
      }
      try { return conv(JSON.parse(t)); } catch (e) { fail("E1012", "json_decode 失败：" + e.message); }
    },
    expect: function (actual, expected) {
      if (!eqv(actual, expected)) fail("E1007", "期望 " + show(expected, true) + "，实际 " + show(actual, true));
      return true;
    },
    hash: function (s) {
      s = String(s); var h = 2166136261;
      for (var i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619); }
      return h >>> 0;
    },
    randi: function (a, b) {
      if (b === undefined) { b = a; a = 0; }
      return a + Math.floor(Math.random() * (b - a));
    },
    seed: function () { return null; },
    now: function () {
      var d = new Date();
      var wd = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"][d.getDay()];
      var mo = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"][d.getMonth()];
      function p2(n) { return n < 10 ? "0" + n : "" + n; }
      return wd + " " + mo + " " + p2(d.getDate()) + " " + p2(d.getHours()) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds()) + " " + d.getFullYear();
    },
    clock: function () { return (g.performance ? performance.now() : Date.now()) / 1000; },
    sleep: function () { fail("E1099", "浏览器里没有阻塞式 sleep，用 timeout(毫秒, fn)"); },
    getenv: function (name, dflt) { return dflt === undefined ? null : dflt; },
    args: function () { return []; },
    system: function () { fail("E1099", "浏览器里不能跑子进程"); },
    exit: function () { fail("E1099", "浏览器里不能 exit"); },
    input: function (prompt) { return g.prompt ? g.prompt(prompt === undefined ? "" : prompt) : null; },
    open: function () { fail("E1099", "浏览器里没有文件系统，用 fetch_json / store_get"); },
    fileread: function () { fail("E1099", "浏览器里没有文件系统"); },
    filewrite: function () { fail("E1099", "浏览器里没有文件系统"); },
    fileappend: function () { fail("E1099", "浏览器里没有文件系统"); },
    fileexists: function () { return false; },
    filelist: function () { return []; },
    filemkdir: function () { fail("E1099", "浏览器里没有文件系统"); },
    filesize: function () { return 0; }
  };

  /* ---------- 浏览器宿主 API（Impor 前端专属内建） ---------- */
  function needDoc() { if (!g.document) fail("E1099", "当前环境没有 document（不在浏览器里）"); }

  var DOM = {
    doc: function (sel) { needDoc(); var el = sel === undefined ? g.document.body : g.document.querySelector(sel); return el || null; },
    doc_all: function (sel) { needDoc(); return Array.prototype.slice.call(g.document.querySelectorAll(sel)); },
    el_new: function (tag, html) {
      needDoc();
      var e = g.document.createElement(tag);
      if (html !== undefined && html !== null) e.innerHTML = html;
      return e;
    },
    el_text: function (e, s) { if (!e) return null; if (s === undefined) return e.textContent; e.textContent = show(s, true); return null; },
    el_html: function (e, s) { if (!e) return null; if (s === undefined) return e.innerHTML; e.innerHTML = s; return null; },
    el_attr: function (e, k, v) {
      if (!e) return null;
      if (v === undefined) return e.getAttribute(k);
      if (v === null) { e.removeAttribute(k); return null; }
      e.setAttribute(k, show(v, true)); return null;
    },
    el_style: function (e, k, v) {
      if (!e) return null;
      if (v === undefined) return e.style[k] || null;
      e.style[k] = v; return null;
    },
    el_add_class: function (e, c) { if (e) e.classList.add(c); return null; },
    el_rm_class: function (e, c) { if (e) e.classList.remove(c); return null; },
    el_has_class: function (e, c) { return !!(e && e.classList.contains(c)); },
    el_toggle: function (e, c, on) {
      if (!e) return null;
      if (on === undefined) e.classList.toggle(c); else if (on) e.classList.add(c); else e.classList.remove(c);
      return null;
    },
    el_append: function (e, child) { if (e) e.appendChild(child); return null; },
    el_remove: function (e) { if (e && e.parentNode) e.parentNode.removeChild(e); return null; },
    el_clear: function (e) { if (e) e.innerHTML = ""; return null; },
    el_show: function (e) { if (e) e.style.display = ""; return null; },
    el_hide: function (e) { if (e) e.style.display = "none"; return null; },
    el_value: function (e, v) { if (!e) return null; if (v === undefined) return e.value; e.value = show(v, true); return null; },
    el_checked: function (e, v) { if (!e) return null; if (v === undefined) return !!e.checked; e.checked = !!v; return null; },
    el_focus: function (e) { if (e) e.focus(); return null; },
    /* on(sel, "click", fn) 或 on(el, "click", fn)；第 4 参给选择器做事件委托 */
    el_on: function (target, evt, fn, delegate) {
      needDoc();
      var node = typeof target === "string" ? g.document.querySelector(target) : target;
      if (!node) return null;
      if (delegate) {
        node.addEventListener(evt, function (e) {
          var hit = e.target.closest(delegate);
          if (hit && node.contains(hit)) fn(hit, e);
        });
      } else {
        node.addEventListener(evt, function (e) { fn(node, e); });
      }
      return null;
    },
    el_form: function (e) {
      if (!e) return new Map();
      var m = new Map();
      var items = e.querySelectorAll("input,select,textarea");
      for (var i = 0; i < items.length; i++) {
        var it = items[i];
        if (!it.name) continue;
        if (it.type === "checkbox") m.set(it.name, !!it.checked);
        else if (it.type === "radio") { if (it.checked) m.set(it.name, it.value); }
        else m.set(it.name, it.value);
      }
      return m;
    },
    store_get: function (k, dflt) {
      try {
        var v = g.localStorage.getItem(k);
        if (v === null) return dflt === undefined ? null : dflt;
        return B.json_decode(v);
      } catch (e) { return dflt === undefined ? null : dflt; }
    },
    store_set: function (k, v) { try { g.localStorage.setItem(k, B.json_encode(v)); } catch (e) { } return null; },
    store_rm: function (k) { try { g.localStorage.removeItem(k); } catch (e) { } return null; },
    timeout: function (ms, fn) { return g.setTimeout(fn, ms); },
    interval: function (ms, fn) { return g.setInterval(fn, ms); },
    cancel: function (id) { g.clearTimeout(id); g.clearInterval(id); return null; },
    raf: function (fn) { return g.requestAnimationFrame(function (t) { fn(t); }); },
    fetch_json: function (url, on_ok, on_err) {
      g.fetch(url, { headers: { "Accept": "application/json" } })
        .then(function (r) { if (!r.ok) throw new Error("HTTP " + r.status); return r.text(); })
        .then(function (t) { if (on_ok) on_ok(B.json_decode(t)); })
        .catch(function (e) { if (on_err) on_err(e.message); else if (g.console) console.error(e); });
      return null;
    },
    fetch_text: function (url, on_ok, on_err) {
      g.fetch(url)
        .then(function (r) { if (!r.ok) throw new Error("HTTP " + r.status); return r.text(); })
        .then(function (t) { if (on_ok) on_ok(t); })
        .catch(function (e) { if (on_err) on_err(e.message); else if (g.console) console.error(e); });
      return null;
    },
    esc: function (s) {
      return show(s, true).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
    },
    loc: function () { return g.location ? g.location.href : ""; },
    goto: function (u) { if (g.location) g.location.href = u; return null; },
    alert: function (s) { if (g.alert) g.alert(show(s, true)); return null; }
  };

  /* ---------- 响应式视图层：组件 / 状态 / keyed diff / 路由 ---------- */
  /* 这一层就是"和 JS 同水平"的那部分：写 h("div", {...}, [...]) 描述界面，
   * 用 cell/val/put 管状态，状态一变自动重渲染并做最小 DOM 改动。
   * 没有虚拟 DOM 库、没有构建插件，全部是本文件里的两百行。 */

  var REACT = { cur: null, q: [], on: false };

  /* DOM 真实动作计数：用来证明"改一行只动一行"，不是嘴上说 */
  var OPS = { create: 0, text: 0, attr: 0, move: 0, rm: 0 };
  function ops_reset() { OPS.create = 0; OPS.text = 0; OPS.attr = 0; OPS.move = 0; OPS.rm = 0; return null; }
  function ops_total() { return OPS.create + OPS.text + OPS.attr + OPS.move + OPS.rm; }

  function reportErr(e) {
    if (g.__impor_report) { try { g.__impor_report(e); return; } catch (e2) { } }
    if (g.console) console.error(e);
  }

  function cell(v) { return { __cell: true, v: v, subs: new Set() }; }

  function val(c) {
    if (c && c.__cell === true) {
      var cur = REACT.cur;
      if (cur) { c.subs.add(cur); if (cur.__deps) cur.__deps.add(c); }
      return c.v;
    }
    return c;
  }

  function put(c, v) {
    if (!c || c.__cell !== true) return v;
    if (c.v === v) return v;
    if (typeof v !== "object" && typeof c.v !== "object" && eqv(c.v, v)) return v;
    c.v = v;
    var subs = [];
    c.subs.forEach(function (f) { subs.push(f); });
    for (var i = 0; i < subs.length; i++) schedule(subs[i]);
    return v;
  }

  function upd(c, fn) { return put(c, fn(val(c))); }

  function schedule(fn) {
    if (REACT.q.indexOf(fn) < 0) REACT.q.push(fn);
    if (REACT.on) return;
    REACT.on = true;
    var run = function () {
      REACT.on = false;
      var q = REACT.q; REACT.q = [];
      for (var i = 0; i < q.length; i++) { try { q[i](); } catch (e) { reportErr(e); } }
    };
    if (typeof queueMicrotask === "function") queueMicrotask(run);
    else Promise.resolve().then(run);
  }

  function plainAttrs(a) {
    var o = {};
    if (!a) return o;
    if (a instanceof Map) { a.forEach(function (v, k) { o[k] = v; }); return o; }
    if (typeof a === "object") { for (var k2 in a) o[k2] = a[k2]; }
    return o;
  }

  /* h(标签, 属性表, 子节点表) —— 属性表可以是 dict(...) 也可以是 merge(...) 的结果 */
  function h(tag, attrs, kids) {
    var a = plainAttrs(attrs);
    var key = a.key === undefined ? null : a.key;
    delete a.key;
    var ks;
    if (kids === undefined || kids === null) ks = [];
    else if (Array.isArray(kids)) ks = kids;
    else ks = [kids];
    return { k: "e", tag: tag, a: a, kids: ks, key: key, dom: null };
  }

  function txt(s) { return { k: "t", s: show(s, true), dom: null }; }
  function raw_html(s) { return { k: "r", s: s === null || s === undefined ? "" : String(s), dom: null }; }
  function dom_node(n) { return { k: "d", dom: n }; }

  /* 列表渲染：each(列表, 组件, 取键函数) —— 给了键，增删改只动那一行 */
  function each(xs, fn, keyfn) {
    var arr = iter(xs);
    var out = [];
    for (var i = 0; i < arr.length; i++) {
      var v = fn(arr[i], i);
      if (keyfn) {
        var kk = keyfn(arr[i], i);
        if (v && v.k === "e") v.key = kk;
      }
      out.push(v);
    }
    return out;
  }

  function merge() {
    var m = new Map();
    for (var i = 0; i < arguments.length; i++) {
      var src = arguments[i];
      if (!src) continue;
      if (src instanceof Map) src.forEach(function (v, k) { m.set(k, v); });
      else for (var k in src) m.set(k, src[k]);
    }
    return m;
  }

  /* 双向绑定：field(状态) 给输入框，box(状态) 给勾选框 */
  function field(c, extra) {
    return merge({ "value": c, "oninput": function (e) { put(c, e.target.value); } }, extra);
  }
  function box(c, extra) {
    return merge({ "checked": c, "onchange": function (e) { put(c, e.target.checked); } }, extra);
  }

  function resolveAttr(v) { return (v && v.__cell === true) ? val(v) : v; }

  function setHandler(node, k, fn) {
    var bag = node.__h || (node.__h = {});
    var type = k.slice(2).toLowerCase();
    var cur = bag[type];
    if (cur && cur.fn === fn) return;
    if (cur) node.removeEventListener(type, cur.wrap);
    var wrap = function (e) { try { fn(e); } catch (err) { reportErr(err); } };
    bag[type] = { fn: fn, wrap: wrap };
    node.addEventListener(type, wrap);
  }

  function setProp(node, k, v) {
    OPS.attr++;
    if (k === "value") {
      var s = (v === null || v === undefined) ? "" : String(v);
      if (node.value !== s) node.value = s;
      return;
    }
    node[k] = !!v;
  }

  function setAttr(node, k, v) {
    OPS.attr++;
    if (v === null || v === undefined || v === false) { node.removeAttribute(k); return; }
    if (v === true) { node.setAttribute(k, ""); return; }
    if (k === "class" || k === "className") { node.className = String(v); return; }
    if (k === "style") {
      if (v && typeof v === "object") {
        var s = "";
        if (v instanceof Map) v.forEach(function (vv, kk) { s += kk + ":" + vv + ";"; });
        else for (var kk2 in v) s += kk2 + ":" + v[kk2] + ";";
        node.style.cssText = s;
      } else node.style.cssText = String(v);
      return;
    }
    if (k === "html") { node.innerHTML = String(v); return; }
    node.setAttribute(k, String(v));
  }

  function unsetAttr(node, k) {
    if (k.indexOf("on") === 0) {
      var bag = node.__h;
      var type = k.slice(2).toLowerCase();
      if (bag && bag[type]) { node.removeEventListener(type, bag[type].wrap); delete bag[type]; }
      return;
    }
    if (k === "value") { node.value = ""; return; }
    if (k === "checked" || k === "selected") { node[k] = false; return; }
    node.removeAttribute(k);
  }

  function applyAttrs(node, oldA, newA) {
    var k;
    if (oldA) for (k in oldA) { if (!(k in newA)) unsetAttr(node, k); }
    for (k in newA) {
      var nv = resolveAttr(newA[k]);
      if (k.indexOf("on") === 0 && typeof nv === "function") { setHandler(node, k, nv); continue; }
      if (k === "value" || k === "checked" || k === "selected") { setProp(node, k, nv); continue; }
      if (oldA && (k in oldA)) {
        var ov = resolveAttr(oldA[k]);
        if (ov === nv && (nv === null || typeof nv !== "object")) continue;
        if (nv && typeof nv === "object" && ov && typeof ov === "object") {
          /* style 之类对象属性：先清再写，避免旧规则残留 */
          node.style.cssText = "";
        }
      }
      setAttr(node, k, nv);
    }
  }

  function flat(list) {
    var out = [];
    if (!list) return out;
    for (var i = 0; i < list.length; i++) {
      var v = list[i];
      if (v === null || v === undefined || v === false || v === true) continue;
      if (Array.isArray(v)) { var inner = flat(v); for (var j = 0; j < inner.length; j++) out.push(inner[j]); continue; }
      if (typeof v === "string" || typeof v === "number") { out.push(txt(v)); continue; }
      if (v.k === "a") { var in2 = flat(v.kids); for (var q2 = 0; q2 < in2.length; q2++) out.push(in2[q2]); continue; }
      out.push(v);
    }
    return out;
  }

  function create(v) {
    OPS.create++;
    switch (v.k) {
      case "t": v.dom = g.document.createTextNode(v.s); return v.dom;
      case "r": {
        var sp = g.document.createElement("span");
        sp.innerHTML = v.s;
        v.dom = sp;
        return sp;
      }
      case "d": return v.dom || v.node;
      case "e": {
        var el = g.document.createElement(v.tag);
        v.dom = el;
        applyAttrs(el, null, v.a);
        var kids = flat(v.kids);
        v.kids = kids;
        for (var i = 0; i < kids.length; i++) el.appendChild(create(kids[i]));
        return el;
      }
    }
    return fail("E1099", "不认识的节点类型 " + (v && v.k));
  }

  function patchOne(oldV, newV) {
    if (!oldV) return create(newV);
    if (oldV.k !== newV.k || (newV.k === "e" && oldV.tag !== newV.tag)) {
      var dom = create(newV);
      if (oldV.dom && oldV.dom.parentNode) oldV.dom.parentNode.replaceChild(dom, oldV.dom);
      return dom;
    }
    if (newV.k === "t") {
      if (oldV.s !== newV.s) { oldV.dom.nodeValue = newV.s; OPS.text++; }
      newV.dom = oldV.dom;
      return newV.dom;
    }
    if (newV.k === "r") {
      if (oldV.s !== newV.s) { oldV.dom.innerHTML = newV.s; OPS.text++; }
      newV.dom = oldV.dom;
      return newV.dom;
    }
    if (newV.k === "d") { newV.dom = oldV.dom || oldV.node; return newV.dom; }
    newV.dom = oldV.dom;
    applyAttrs(newV.dom, oldV.a, newV.a);
    patchKids(newV.dom, oldV.kids, newV.kids);
    return newV.dom;
  }

  function patchKids(parent, olds, news) {
    var o = flat(olds), n = flat(news);
    var byKey = new Map();
    var i;
    for (i = 0; i < o.length; i++) {
      if (o[i].key !== null && o[i].key !== undefined) byKey.set(o[i].key, o[i]);
    }
    var used = new Set();
    var next = [];
    for (i = 0; i < n.length; i++) {
      var node = n[i];
      var old = null;
      if (node.key !== null && node.key !== undefined) {
        if (byKey.has(node.key)) { old = byKey.get(node.key); byKey.delete(node.key); }
      } else if (o[i] && (o[i].key === null || o[i].key === undefined) && !used.has(o[i])) {
        old = o[i];
      }
      if (old) used.add(old);
      next.push(old ? patchOne(old, node) : create(node));
    }
    /* 顺序修正：按目标顺序把节点摆到位 */
    var ref = parent.firstChild;
    for (i = 0; i < next.length; i++) {
      var d = next[i];
      if (d === ref) ref = ref.nextSibling;
      else { parent.insertBefore(d, ref); OPS.move++; }
    }
    /* 删掉这一轮没用到的旧节点 */
    for (i = 0; i < o.length; i++) {
      if (!used.has(o[i]) && o[i].dom && o[i].dom.parentNode) { o[i].dom.parentNode.removeChild(o[i].dom); OPS.rm++; }
    }
    return next;
  }

  function here() {
    var hh = g.location ? String(g.location.hash || "") : "";
    hh = hh.replace(/^#/, "");
    if (!hh) return "/";
    if (hh.charAt(0) !== "/") hh = "/" + hh;
    return hh;
  }

  function go(p) {
    if (!g.location) return null;
    var t = String(p);
    if (t.charAt(0) !== "#") t = "#" + t;
    g.location.hash = t;
    return null;
  }

  /* mount_app("#app", 视图函数) 或 mount_app("#app", 路由表) */
  function mount_app(sel, def) {
    needDoc();
    var root = typeof sel === "string" ? g.document.querySelector(sel) : sel;
    if (!root) fail("E1099", "挂载点不存在：" + show(sel, true));
    var isRouter = def instanceof Map;

    function pick() {
      if (!isRouter) return def();
      var path = here();
      var fn = def.has(path) ? def.get(path) : (def.has("*") ? def.get("*") : null);
      if (!fn) return h("div", { "class": "route-miss" }, [txt("这里还没有页面：" + path)]);
      return fn(path);
    }

    var render = function () {
      var prev = REACT.cur;
      render.__deps.forEach(function (c) { c.subs.delete(render); });
      render.__deps.clear();
      REACT.cur = render;
      try {
        var nodes = flat([pick()]);
        if (nodes.length !== 1) fail("E1099", "页面根节点必须正好一个元素，现在是 " + nodes.length + " 个");
        var dom = root.__v ? patchOne(root.__v, nodes[0]) : create(nodes[0]);
        if (!root.__v) {
          while (root.firstChild) root.removeChild(root.firstChild);
          root.appendChild(dom);
        }
        root.__v = nodes[0];
        var cb = g.__impor_after;
        if (cb) { g.__impor_after = null; cb(null); }
      } catch (e) {
        reportErr(e);
      } finally {
        REACT.cur = prev;
      }
    };
    render.__deps = new Set();

    if (isRouter) {
      g.__impor_render = render;
      if (!g.__impor_router_on) {
        g.__impor_router_on = true;
        g.addEventListener("hashchange", function () {
          if (g.__impor_render) g.__impor_render();
          if (g.scrollTo) g.scrollTo(0, 0);
        });
      }
    }
    render();
    return null;
  }

  function title(s) { if (g.document) g.document.title = show(s, true); return null; }
  function after_render(fn) { g.__impor_after = fn; return null; }
  function on_win(evt, fn) { if (g.addEventListener) g.addEventListener(evt, function (e) { try { fn(e); } catch (e2) { reportErr(e2); } }); return null; }
  function on_doc(evt, fn) { if (g.document) g.document.addEventListener(evt, function (e) { try { fn(e); } catch (e2) { reportErr(e2); } }); return null; }

  var VIEW = {
    h: h, txt: txt, raw_html: raw_html, dom_node: dom_node, each: each,
    cell: cell, val: val, put: put, upd: upd, merge: merge,
    field: field, box: box, mount_app: mount_app,
    here: here, go: go, title: title, on_win: on_win, on_doc: on_doc,
    after_render: after_render, ops_total: ops_total, ops_reset: ops_reset
  };

  var API = {
    ImporError: ImporError, fail: fail, show: show, fmt: fmt, typeName: typeName,
    add: add, sub: sub, mul: mul, div: div, idiv: idiv, mod: mod, neg: neg,
    eq: eqv, ne: function (a, b) { return !eqv(a, b); },
    lt: function (a, b) { return cmp(a, b, "<"); },
    le: function (a, b) { return cmp(a, b, "<="); },
    gt: function (a, b) { return cmp(a, b, ">"); },
    ge: function (a, b) { return cmp(a, b, ">="); },
    inOp: inOp,
    idx: idx, setIdx: setIdx, slice: slice, mget: mget, mcall: mcall, len: len, iter: iter, truthy: truthy,
    B: B
  };
  for (var k in B) API[k] = B[k];
  for (var k2 in DOM) API[k2] = DOM[k2];
  for (var k3 in VIEW) API[k3] = VIEW[k3];

  g.__i = API;
  if (!g.__impor_out) {
    g.__impor_out = function (line) {
      var el = g.document && g.document.getElementById("impor-console");
      if (el) {
        var d = g.document.createElement("div");
        d.className = "ln";
        d.textContent = line;
        el.appendChild(d);
        el.scrollTop = el.scrollHeight;
      }
      if (g.console) g.console.log(line);
    };
  }
})(typeof globalThis !== "undefined" ? globalThis : window);
