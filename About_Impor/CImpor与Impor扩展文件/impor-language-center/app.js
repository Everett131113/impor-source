/* ============================================================
   Impor 语言中心 · 交互
   数据全部来自同目录 data.js（由 Impor 发布包导出，不含手写条目）
   ============================================================ */
(function () {
  "use strict";

  var D = window.IMPOR_DATA;
  var doc = document;

  /* ---------------- 索引：四类条目合成一张检索表 ---------------- */

  var ITEMS = [];

  D.entries.forEach(function (e) {
    ITEMS.push({
      type: "语法",
      bucket: (e.kind === "内建函数") ? "内建" : "关键字",
      kindLabel: e.kind === "内建函数" ? "内建" : e.kind,
      name: e.name,
      sub: firstLine(e.meaning),
      blob: [e.name, e.meaning, e.format, e.example, e.explain].join(" ").toLowerCase(),
      ref: e
    });
  });

  D.std.forEach(function (m) {
    ITEMS.push({
      type: "标准库",
      bucket: "标准库",
      kindLabel: "标准库",
      name: m.name,
      alias: "std." + m.name,
      sub: cleanStd(m.summary),
      blob: ["std." + m.name + " " + m.name + " " + m.summary + " " +
        m.funcs.map(function (f) { return f.name; }).join(" ")].join(" ").toLowerCase(),
      ref: m
    });
  });

  D.cli.forEach(function (c) {
    ITEMS.push({
      type: "CLI",
      bucket: "CLI",
      kindLabel: "CLI",
      name: c.name,
      alias: "impor " + c.name,
      sub: c.desc || c.usage,
      blob: [c.name, "impor " + c.name, c.usage, c.desc].join(" ").toLowerCase(),
      ref: c
    });
  });

  D.errors.forEach(function (e) {
    ITEMS.push({
      type: "错误码",
      bucket: "错误码",
      kindLabel: e.kind === "运行错误" ? "运行" : (e.code.indexOf("E2") === 0 ? "语法" : "闸门"),
      name: e.code,
      sub: e.title + " · " + e.name,
      blob: [e.code, e.name, e.title, e.trigger, e.why, e.fix].join(" ").toLowerCase(),
      ref: e
    });
  });

  var ERROR_BY_CODE = {};
  D.errors.forEach(function (e) { ERROR_BY_CODE[e.code] = e; });

  var KEYWORD_SET = {};
  D.keywords.forEach(function (k) { KEYWORD_SET[k] = true; });
  var BUILTIN_SET = {};
  ["runtime", "host", "interpreter_only"].forEach(function (g) {
    (D.builtins[g] || []).forEach(function (n) { BUILTIN_SET[n] = true; });
  });

  /* ---------------- 小工具 ---------------- */

  function firstLine(s) {
    return String(s || "").split("\n")[0].trim();
  }

  function cleanStd(s) {
    return String(s || "").replace(/^std\/[a-z0-9_]+\.impor\s*[—\-]\s*/i, "");
  }

  function esc(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  function keyOf(it) { return it.type + ":" + it.name; }

  function highlightMatch(text, q) {
    var safe = esc(text);
    if (!q) { return safe; }
    var qi = safe.toLowerCase().indexOf(q.toLowerCase());
    if (qi < 0) { return safe; }
    return safe.slice(0, qi) + "<mark>" + safe.slice(qi, qi + q.length) + "</mark>" + safe.slice(qi + q.length);
  }

  function countBucket(b) {
    return ITEMS.filter(function (i) { return i.bucket === b; }).length;
  }

  /* ---------------- Impor 代码着色（对齐官网编辑器的配色） ---------------- */

  var TOKEN_RE = /("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')|(\/\/[^\n]*|#[^\n]*)|([A-Za-z_][A-Za-z0-9_]*)|(\d+(?:\.\d+)?)/g;

  function highlightLine(line) {
    var out = "", last = 0, m;
    TOKEN_RE.lastIndex = 0;
    while ((m = TOKEN_RE.exec(line)) !== null) {
      if (m.index > last) { out += esc(line.slice(last, m.index)); }
      var tok = m[0];
      if (m[1]) { out += '<span class="s">' + esc(tok) + "</span>"; }
      else if (m[2]) { out += '<span class="c">' + esc(tok) + "</span>"; }
      else if (m[3]) {
        var cls = KEYWORD_SET[tok] ? "k" : (BUILTIN_SET[tok] ? "f" : "o");
        out += '<span class="' + cls + '">' + esc(tok) + "</span>";
      } else { out += '<span class="n">' + esc(tok) + "</span>"; }
      last = m.index + tok.length;
    }
    if (last < line.length) { out += esc(line.slice(last)); }
    return out || "&nbsp;";
  }

  function codeBlock(code, label) {
    var lines = String(code).split("\n");
    var html = lines.map(function (ln, i) {
      return '<span class="ln">' + (i + 1) + "</span>" + highlightLine(ln);
    }).join("\n");

    return '<div class="code-box"><div class="code-bar"><span>' + esc(label || "例子") +
      '</span><span class="cb-spacer"></span><button class="copy-btn" type="button" data-copy="' +
      esc(code) + '">复制</button></div><pre class="code-body">' + html + "</pre></div>";
  }

  function copyText(text, done) {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(function () { done(true); }, fallback);
    } else { fallback(); }

    function fallback() {
      try {
        var ta = doc.createElement("textarea");
        ta.value = text;
        ta.style.position = "fixed";
        ta.style.top = "-1000px";
        doc.body.appendChild(ta);
        ta.select();
        var ok = doc.execCommand("copy");
        doc.body.removeChild(ta);
        done(!!ok);
      } catch (err) { done(false); }
    }
  }

  doc.addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest(".copy-btn") : null;
    if (!btn) { return; }
    copyText(btn.getAttribute("data-copy") || "", function (ok) {
      btn.textContent = ok ? "已复制" : "复制失败";
      if (ok) { btn.setAttribute("data-copied", "1"); }
      setTimeout(function () {
        btn.textContent = "复制";
        btn.removeAttribute("data-copied");
      }, 1400);
    });
  });

  /* ---------------- 顶栏指示灯 ---------------- */

  function matrixStats() {
    var stats = {};
    D.matrix.backends.forEach(function (b) {
      stats[b.key] = { label: b.label, ok: 0, warn: 0, fail: 0, total: D.matrix.rows.length };
    });
    D.matrix.rows.forEach(function (r) {
      D.matrix.backends.forEach(function (b) {
        var cell = r.backends[b.key];
        if (!cell) { return; }
        if (cell.state === "ok") { stats[b.key].ok++; }
        else if (cell.state === "warn") { stats[b.key].warn++; }
        else { stats[b.key].fail++; }
      });
    });
    return stats;
  }

  var MSTATS = matrixStats();

  function toneOf(ok, total) {
    var ratio = total ? ok / total : 0;
    if (ratio >= 0.9) { return "ok"; }
    if (ratio >= 0.5) { return "warn"; }
    return "fail";
  }

  function renderTopLamps() {
    doc.getElementById("topLamps").innerHTML = D.matrix.backends.map(function (b) {
      var s = MSTATS[b.key];
      var tip = b.label + "：20 项能力里 " + s.ok + " 项完全一致、" +
        s.warn + " 项有差异、" + s.fail + " 项被拒绝";
      return '<span class="lamp-group" title="' + esc(tip) + '"><i class="lamp" data-state="' +
        toneOf(s.ok, s.total) + '"></i><span class="lamp-label"><span>' + esc(b.label) +
        "</span><b>" + s.ok + "/" + s.total + "</b></span></span>";
    }).join("");

    doc.getElementById("topMeta").textContent =
      "v" + D.meta.version + " · " + D.meta.counts.entries + " 条语法条目 · " + ITEMS.length + " 条可检索";
  }

  function renderRailStats() {
    var stats = [
      { n: D.meta.counts.keywords, l: "保留字" },
      { n: D.meta.counts.builtins, l: "内建" },
      { n: D.meta.counts.std, l: "标准库" },
      { n: D.meta.counts.cli, l: "CLI 命令" },
      { n: D.meta.counts.errors, l: "错误码" },
      { n: D.meta.counts.entries, l: "语法条目" }
    ];
    doc.getElementById("railStats").innerHTML = stats.map(function (s) {
      return '<div class="stat"><b>' + s.n + "</b><span>" + s.l + "</span></div>";
    }).join("");
  }

  function renderFoot() {
    doc.getElementById("footStamp").textContent =
      "IMPOR " + D.meta.version + " 语言中心 · 能力矩阵实测于 " + (D.caps.generated || "未知时间") +
      "（Python " + D.caps.python + "）· 静态离线手册，查询不联网";
  }

  /* ---------------- 路由 ---------------- */

  var VIEWS = ["search", "diagnose", "matrix"];

  var state = {
    view: "search",
    q: "",
    filter: "全部",
    selectedKey: null,
    diagActive: null,
    matrixBackends: {},
    matrixState: "全部",
    reasonRow: null
  };

  D.matrix.backends.forEach(function (b) { state.matrixBackends[b.key] = true; });

  function route() {
    var hash = (location.hash || "").replace(/^#\//, "");
    state.view = VIEWS.indexOf(hash) >= 0 ? hash : "search";
    VIEWS.forEach(function (v) {
      doc.getElementById("view-" + v).hidden = (v !== state.view);
    });
    Array.prototype.forEach.call(doc.querySelectorAll(".nav-item"), function (b) {
      if (b.getAttribute("data-view") === state.view) { b.setAttribute("aria-current", "page"); }
      else { b.removeAttribute("aria-current"); }
    });
    if (state.view === "matrix") { renderMatrix(); }
    if (state.view === "diagnose") { doc.getElementById("paste").focus(); }
  }

  Array.prototype.forEach.call(doc.querySelectorAll(".nav-item"), function (b) {
    b.addEventListener("click", function () { location.hash = "#/" + b.getAttribute("data-view"); });
  });

  window.addEventListener("hashchange", route);

  /* ============================================================
     检索
     ============================================================ */

  var TYPE_ORDER = ["全部", "关键字", "内建", "标准库", "CLI", "错误码"];
  var hitIndexAt = -1;

  function filtered() {
    var q = state.q.trim().toLowerCase();
    var out = [];
    for (var i = 0; i < ITEMS.length; i++) {
      var it = ITEMS[i];
      if (state.filter !== "全部" && it.bucket !== state.filter) { continue; }
      var score = 0;
      if (q) {
        var names = [it.name];
        if (it.alias) { names.push(it.alias); }
        for (var n = 0; n < names.length; n++) {
          var nm = names[n].toLowerCase();
          var s = 0;
          if (nm === q) { s = 100; }
          else if (nm.indexOf(q) === 0) { s = 92; }
          else if (nm.indexOf(q) > 0) { s = 78; }
          if (s > score) { score = s; }
        }
        if (!score) {
          if ((it.sub || "").toLowerCase().indexOf(q) >= 0) { score = 52; }
          else if (it.blob.indexOf(q) >= 0) { score = 30; }
          else { continue; }
        }
      }
      out.push({ it: it, score: score });
    }
    if (q) {
      out.sort(function (a, b) {
        return (b.score - a.score) || a.it.name.localeCompare(b.it.name);
      });
    }
    return out.map(function (x) { return x.it; });
  }

  function renderTypeChips() {
    var wrap = doc.getElementById("typeChips");
    wrap.innerHTML = TYPE_ORDER.map(function (t) {
      var n = (t === "全部") ? ITEMS.length : countBucket(t);
      return '<button class="chip" type="button" data-type="' + t + '" aria-pressed="' +
        (state.filter === t ? "true" : "false") + '">' + t +
        '<span class="chip-n">' + n + "</span></button>";
    }).join("");

    Array.prototype.forEach.call(wrap.querySelectorAll(".chip"), function (c) {
      c.addEventListener("click", function () {
        state.filter = c.getAttribute("data-type");
        state.selectedKey = null;
        hitIndexAt = -1;
        renderTypeChips();
        renderSearch();
      });
    });
  }

  function renderSearch() {
    var list = doc.getElementById("hitList");
    var items = filtered();
    var q = state.q.trim();
    var overviewMode = !q && state.filter === "全部" && !state.selectedKey;

    var selKey = state.selectedKey;
    if (selKey && !items.some(function (x) { return keyOf(x) === selKey; })) { selKey = null; }
    if (!selKey && !overviewMode && items.length) { selKey = keyOf(items[0]); }
    state.selectedKey = selKey;

    doc.getElementById("listCount").textContent = items.length + " 条";
    doc.getElementById("listHint").textContent = q ? "按匹配度排序" : "按发布包顺序";

    if (!items.length) {
      list.innerHTML = '<li class="list-empty">没有匹配项。把词缩短一点，或者点上面的分类换个范围。</li>';
      renderDetail(null);
      return;
    }

    list.innerHTML = items.slice(0, 400).map(function (it) {
      return '<li><button class="hit" type="button" data-key="' + esc(keyOf(it)) + '" aria-selected="' +
        (keyOf(it) === selKey ? "true" : "false") + '"><span class="hit-name">' +
        highlightMatch(it.name, q) + '</span><span class="hit-kind">' + esc(it.kindLabel) +
        '</span><span class="hit-sub">' + esc(firstLine(it.sub).slice(0, 92)) + "</span></button></li>";
    }).join("");

    if (items.length > 400) {
      list.insertAdjacentHTML("beforeend",
        '<li class="list-empty">已显示前 400 条。输入更具体的词可以缩小范围。</li>');
    }

    Array.prototype.forEach.call(list.querySelectorAll(".hit"), function (b) {
      b.addEventListener("click", function () { selectKey(b.getAttribute("data-key")); });
    });

    var current = selKey ? items.filter(function (x) { return keyOf(x) === selKey; })[0] : null;
    hitIndexAt = current ? items.indexOf(current) : -1;
    renderDetail(current);
  }

  function selectKey(key) {
    state.selectedKey = key;
    var items = filtered();
    Array.prototype.forEach.call(doc.querySelectorAll("#hitList .hit"), function (b) {
      b.setAttribute("aria-selected", b.getAttribute("data-key") === key ? "true" : "false");
    });
    hitIndexAt = items.map(function (x) { return keyOf(x); }).indexOf(key);
    renderDetail(items.filter(function (x) { return keyOf(x) === key; })[0] || null);
  }

  /* ---------------- 手册页结构 ---------------- */

  function pins(left, right) {
    return '<div class="paper-pins"><span class="pin-dot"></span><span>' + esc(left) + "</span>" +
      '<span class="pin-spacer"></span><span class="pin-doc">' + esc(right || "") + "</span></div>";
  }

  function block(label, inner) {
    return '<div class="block"><div class="block-label">' + esc(label) + "</div>" + inner + "</div>";
  }

  function renderDetail(it) {
    var paper = doc.getElementById("detail");
    if (!it) { paper.innerHTML = renderOverview(); return; }

    if (it.type === "语法") { paper.innerHTML = renderEntryPage(it); }
    else if (it.type === "标准库") { paper.innerHTML = renderStdPage(it); }
    else if (it.type === "CLI") { paper.innerHTML = renderCliPage(it); }
    else { paper.innerHTML = renderErrorPage(it); }
  }

  function renderEntryPage(it) {
    var e = it.ref;
    var tags = '<span class="tag">' + esc(e.kind) + "</span>";
    if (e.status && e.status !== "active") { tags += '<span class="tag tag-hot">' + esc(e.status) + "</span>"; }
    if (e.doc_source) { tags += '<span class="tag">' + esc(e.doc_source.replace("impor/", "")) + "</span>"; }

    var parts = [];
    parts.push(pins("语法条目 · " + e.kind, e.doc_source || ""));
    parts.push('<div class="paper-body">');
    parts.push('<div class="paper-kicker">' + tags + "</div>");
    parts.push('<h2 class="paper-title">' + esc(e.name) + "</h2>");
    parts.push('<p class="paper-lede">' + esc(e.meaning) + "</p>");
    parts.push('<hr class="rule">');

    parts.push(block("格式", e.format
      ? '<div class="fmt-box">' + esc(e.format) + "</div>"
      : '<p class="empty-note">发布包没有给出这一条的标准写法。</p>'));

    if (e.example && e.example !== "——") {
      parts.push(block("例子", codeBlock(e.example, "可直接抄的最小程序")));
    } else {
      parts.push(block("例子",
        '<p class="empty-note">发布包里这一条没有附示例。写完用 <code>impor check 脚本.impor</code> 验证最稳。</p>'));
    }

    if (e.explain) {
      parts.push(block("例子说明", '<p class="block-text">' + esc(e.explain) + "</p>"));
    }

    if (e.category) {
      var catText = {
        runtime: "归在 runtime 组（运行时内建）。具体哪个后端真正提供，以能力矩阵的实测为准。",
        host: "归在 host 组（宿主侧内建）。",
        interpreter_only: "归在 interpreter_only 组——只在解释器里提供。"
      }[e.category] || ("分组：" + e.category);
      parts.push(block("后端归属",
        '<p class="block-text"><code>' + esc(e.category) + "</code> · " + esc(catText) + "</p>"));
    }

    parts.push("</div>");
    parts.push('<div class="paper-foot"><span>' + esc(e.doc_source || "impor/syntax_ref.py") +
      '</span><span class="pf-spacer"></span><span>REPL 里 help(' + esc(e.name) +
      ") 显示同一份条目</span></div>");
    return parts.join("");
  }

  function renderStdPage(it) {
    var m = it.ref;
    var parts = [];
    parts.push(pins("标准库模块", "impor/std/" + m.name + ".impor"));
    parts.push('<div class="paper-body">');
    parts.push('<div class="paper-kicker"><span class="tag">标准库</span><span class="tag">' +
      m.funcs.length + ' 个公开函数</span><span class="tag">' + m.lines + " 行</span></div>");
    parts.push('<h2 class="paper-title">std.' + esc(m.name) + "</h2>");
    parts.push('<p class="paper-lede">' +
      esc(cleanStd(m.summary) || "模块头注释没有留下概述，公开函数见下。") + "</p>");
    parts.push('<hr class="rule">');
    parts.push(block("调用方式", '<div class="fmt-box">import std.' + esc(m.name) + "</div>"));

    if (m.funcs.length) {
      parts.push(block("公开函数（从模块源码的 def 里取）",
        m.funcs.map(function (f) {
          return '<div class="fmt-box" style="margin-bottom:6px">' + esc(f.name) + "(" + esc(f.params) + ")</div>";
        }).join("")));
    } else {
      parts.push(block("公开函数", '<p class="empty-note">该模块没有用 def 暴露函数，可能是常量或数据类型。</p>'));
    }

    parts.push("</div>");
    parts.push('<div class="paper-foot"><span>impor/std/' + esc(m.name) +
      '</span><span class="pf-spacer"></span><span>名字以 _ 开头的函数是内部实现，未列出</span></div>');
    return parts.join("");
  }

  function renderCliPage(it) {
    var c = it.ref;
    var parts = [];
    parts.push(pins("命令行子命令", "impor/cli.py"));
    parts.push('<div class="paper-body">');
    parts.push('<div class="paper-kicker"><span class="tag">CLI</span></div>');
    parts.push('<h2 class="paper-title">impor ' + esc(c.name) + "</h2>");
    parts.push('<p class="paper-lede">' + esc(c.desc || "发布包的子命令帮助里没有这一条的描述。") + "</p>");
    parts.push('<hr class="rule">');
    parts.push(block("用法", '<div class="fmt-box">' + esc(c.usage || ("impor " + c.name)) + "</div>"));
    parts.push(block("查帮助", '<div class="fmt-box">impor help ' + esc(c.name) + "</div>"));
    parts.push("</div>");
    parts.push('<div class="paper-foot"><span>SUBCOMMAND_HELP · impor/cli.py</span></div>');
    return parts.join("");
  }

  function renderErrorPage(it) {
    var e = it.ref;
    var parts = [];
    parts.push(pins(e.kind, e.anchor));
    parts.push('<div class="paper-body">');
    parts.push('<div class="paper-kicker"><span class="tag tag-hot">' + esc(e.code) + "</span>" +
      '<span class="tag">' + esc(e.name) + "</span></div>");
    parts.push('<h2 class="paper-title paper-title-serif" style="font-size:24px">' + esc(e.title) + "</h2>");
    parts.push('<p class="paper-lede">' + esc(e.why || "文档没有给出一句话解释。") + "</p>");
    parts.push('<hr class="rule">');

    if (e.trigger) {
      var trig = e.trigger.replace(/^示例：/m, "");
      var looksCode = trig.indexOf("\n") >= 0 && /[=(){}"]/.test(trig);
      parts.push(block("典型触发", looksCode
        ? codeBlock(trig, "会撞上这个码的写法")
        : '<p class="block-text">' + esc(trig) + "</p>"));
    }
    if (e.fix) { parts.push(block("怎么修", '<p class="block-text">' + esc(e.fix) + "</p>")); }
    if (e.example && e.example !== "——") {
      parts.push(block("最小示例", codeBlock(e.example, "会触发 " + e.code)));
    }
    parts.push(block("文档锚点", '<div class="fmt-box">' + esc(e.anchor) + "</div>"));
    parts.push("</div>");
    parts.push('<div class="paper-foot"><span>docs/errors.md · impor explain ' + esc(e.code) + "</span></div>");
    return parts.join("");
  }

  function renderOverview() {
    var c = D.meta.counts;
    var cells = [
      { n: c.keywords, l: "保留字" }, { n: c.builtins, l: "内建函数" },
      { n: c.std, l: "标准库模块" }, { n: c.cli, l: "CLI 命令" },
      { n: c.errors, l: "错误码" }, { n: c.entries, l: "语法条目" }
    ];
    return pins("IMPOR " + D.meta.version, "四类条目一张表") +
      '<div class="paper-body">' +
      '<h2 class="paper-title paper-title-serif" style="font-size:28px">先认路，再写代码</h2>' +
      '<p class="overview-lede">这份手册只回答三件事：某个名字怎么用、报错为什么发生、某个写法在哪个后端跑得通。' +
      "条目全部从 Impor 发布包中导出，页面不联网，也不补编。</p>" +
      '<div class="ov-grid">' + cells.map(function (x) {
        return '<div class="ov-cell"><b>' + x.n + "</b><span>" + x.l + "</span></div>";
      }).join("") + "</div>" +
      '<ul class="ov-list">' +
      "<li><b>检索</b><span>输一个名字，看它的意思、格式和可直接抄的例子；左侧列表支持上下键选择。</span></li>" +
      "<li><b>诊断</b><span>把解释器输出的整段报错粘进去，拆成「是什么、为什么、怎么修、文档在哪」。</span></li>" +
      "<li><b>能力矩阵</b><span>20 个能力项 × 6 条后端路径，再加 11 个用例 × 6 条路径的实测记录，能看出哪块只有解释器支持。</span></li>" +
      "<li><b>数据来源</b><span><code>api_baseline.json</code> · <code>syntax_ref.py</code> · <code>builtins.py</code> · <code>errors.md</code> · <code>能力矩阵.md</code> · <code>CAPABILITIES.json</code></span></li>" +
      "</ul></div>" +
      '<div class="paper-foot"><span>口径</span><span class="pf-spacer"></span><span>' +
      esc(D.meta.obligation) + "</span></div>";
  }

  var qInput = doc.getElementById("q");
  var qTimer = null;
  qInput.addEventListener("input", function () {
    clearTimeout(qTimer);
    qTimer = setTimeout(function () {
      state.q = qInput.value;
      state.selectedKey = null;
      hitIndexAt = -1;
      renderSearch();
    }, 120);
  });

  qInput.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") {
      qInput.value = ""; state.q = ""; state.selectedKey = null; renderSearch(); return;
    }
    if (ev.key !== "ArrowDown" && ev.key !== "ArrowUp") { return; }
    ev.preventDefault();
    var items = filtered();
    if (!items.length) { return; }
    var step = ev.key === "ArrowDown" ? 1 : -1;
    if (hitIndexAt < 0) { hitIndexAt = 0; } else { hitIndexAt = Math.min(items.length - 1, Math.max(0, hitIndexAt + step)); }
    selectKey(keyOf(items[hitIndexAt]));
    var row = doc.querySelector('#hitList .hit[aria-selected="true"]');
    if (row && row.scrollIntoView) { row.scrollIntoView({ block: "nearest" }); }
  });

  /* ============================================================
     诊断
     ============================================================ */

  var pasteEl = doc.getElementById("paste");

  var SAMPLE = [
    "impor: 运行错误: 第 5 行: OverflowError: 整数溢出：超出 64 位有符号整数范围（加法） [E1012]",
    "    （设 IMPOR_DEBUG=1 可查看完整调试栈）",
    "  4 │ var big = 9223372036854775807",
    "  5 │ print(big + 1)",
    "    │ ^^^^^^^^",
    "  为什么： 交付层把整数固定为 int64（−9223372036854775808 ~ 9223372036854775807）。",
    "  修复： 缩小数值范围，或把大数拆成多步并检查边界。",
    "  文档： docs/errors.md#E1012"
  ].join("\n");

  function detectCodes(text) {
    var found = [], seen = {}, m;
    var re = /\bE\d{4}\b/g;
    while ((m = re.exec(text)) !== null) {
      if (ERROR_BY_CODE[m[0]] && !seen[m[0]]) { seen[m[0]] = true; found.push(m[0]); }
    }
    if (!found.length) {
      D.errors.forEach(function (e) {
        if (e.name && e.name !== "SyntaxError" && text.indexOf(e.name) >= 0 && !seen[e.code]) {
          seen[e.code] = true; found.push(e.code);
        }
      });
    }
    return found;
  }

  function executeDiagnose() {
    var text = String(pasteEl.value || "");
    var hint = doc.getElementById("pasteHint");
    var out = doc.getElementById("diagResult");
    var codes = detectCodes(text);

    if (!codes.length) {
      hint.textContent = text.trim() ? "没认出错误码" : "";
      out.innerHTML = text.trim()
        ? '<p class="empty-note" style="margin-top:20px">这段文本里没有可识别的错误码或异常名。Impor 的报错末行一定带一个 E 开头的四位码，粘那一行最省事。</p>'
        : "";
      return;
    }

    hint.textContent = "认出 " + codes.length + " 个码";
    if (!state.diagActive || codes.indexOf(state.diagActive) < 0) { state.diagActive = codes[0]; }

    var chips = codes.length > 1
      ? '<div class="chips" style="margin-bottom:14px">' + codes.map(function (c) {
        return '<button class="chip" type="button" data-diag="' + c + '" aria-pressed="' +
          (c === state.diagActive ? "true" : "false") + '">' + c + "</button>";
      }).join("") + "</div>"
      : "";

    out.innerHTML = chips + '<div style="margin-top:6px">' +
      renderErrorPage({ type: "错误码", ref: ERROR_BY_CODE[state.diagActive] }) + "</div>";

    Array.prototype.forEach.call(out.querySelectorAll("[data-diag]"), function (b) {
      b.addEventListener("click", function () {
        state.diagActive = b.getAttribute("data-diag");
        executeDiagnose();
      });
    });
  }

  var pasteTimer = null;
  pasteEl.addEventListener("input", function () {
    clearTimeout(pasteTimer);
    pasteTimer = setTimeout(executeDiagnose, 200);
  });

  doc.getElementById("btnSample").addEventListener("click", function () {
    pasteEl.value = SAMPLE;
    state.diagActive = null;
    executeDiagnose();
  });

  doc.getElementById("btnClear").addEventListener("click", function () {
    pasteEl.value = "";
    state.diagActive = null;
    executeDiagnose();
  });

  function renderCodesIndex() {
    var groups = [
      { title: "运行错误 E1xxx", test: function (e) { return e.code.indexOf("E1") === 0 && e.code.indexOf("E102") !== 0; } },
      { title: "资源闸门 E102x（仅 --stable）", test: function (e) { return e.code.indexOf("E102") === 0; } },
      { title: "语法 / 编译期 E2xxx", test: function (e) { return e.code.indexOf("E2") === 0; } }
    ];

    doc.getElementById("codesIndex").innerHTML = groups.map(function (g) {
      var list = D.errors.filter(g.test);
      return '<div class="codes-group"><div class="codes-group-title">' + g.title + " · " + list.length + " 个</div>" +
        list.map(function (e) {
          return '<button class="code-row" type="button" data-code="' + e.code + '"><b>' + e.code +
            "</b><span>" + esc(e.title) + "</span></button>";
        }).join("") + "</div>";
    }).join("");

    doc.getElementById("codesCount").textContent = D.errors.length + " 个";

    Array.prototype.forEach.call(doc.querySelectorAll(".code-row"), function (b) {
      b.addEventListener("click", function () {
        pasteEl.value = b.getAttribute("data-code");
        state.diagActive = b.getAttribute("data-code");
        executeDiagnose();
        Array.prototype.forEach.call(doc.querySelectorAll(".code-row"), function (x) {
          x.setAttribute("aria-current", x === b ? "true" : "false");
        });
      });
    });
  }

  /* ============================================================
     能力矩阵
     ============================================================ */

  function renderMatrix() {
    renderScoreboard();
    renderBackendChips();
    renderStateChips();
    renderMatrixTable();
    renderViolations();
    renderCapsTable();
  }

  function renderScoreboard() {
    doc.getElementById("scoreboard").innerHTML = D.matrix.backends.map(function (b) {
      var s = MSTATS[b.key];
      var tone = toneOf(s.ok, s.total);
      var pct = s.total ? Math.round((s.ok / s.total) * 100) : 0;
      return '<div class="score"><div class="score-top"><i class="lamp" data-state="' + tone +
        '"></i><span class="score-label">' + esc(b.label) + '</span></div><div class="score-num">' +
        s.ok + "<i>/" + s.total + '</i></div><div class="score-bar"><i data-tone="' + tone +
        '" style="width:' + pct + '%"></i></div></div>';
    }).join("");
  }

  function renderBackendChips() {
    var wrap = doc.getElementById("backendChips");
    wrap.innerHTML = D.matrix.backends.map(function (b) {
      return '<button class="chip" type="button" data-backend="' + b.key + '" aria-pressed="' +
        (state.matrixBackends[b.key] ? "true" : "false") + '">' + esc(b.label) +
        '<span class="chip-n">' + MSTATS[b.key].ok + "/" + MSTATS[b.key].total + "</span></button>";
    }).join("");

    Array.prototype.forEach.call(wrap.querySelectorAll(".chip"), function (c) {
      c.addEventListener("click", function () {
        var key = c.getAttribute("data-backend");
        var on = D.matrix.backends.filter(function (b) { return state.matrixBackends[b.key]; });
        if (state.matrixBackends[key] && on.length === 1) { return; }
        state.matrixBackends[key] = !state.matrixBackends[key];
        renderBackendChips();
        renderMatrixTable();
      });
    });
  }

  var STATE_OPTIONS = ["全部", "仅通过", "含差异", "含拒绝"];

  function renderStateChips() {
    var wrap = doc.getElementById("stateChips");
    wrap.innerHTML = STATE_OPTIONS.map(function (o) {
      return '<button class="chip" type="button" data-state-filter="' + o + '" aria-pressed="' +
        (state.matrixState === o ? "true" : "false") + '">' + o + "</button>";
    }).join("");

    Array.prototype.forEach.call(wrap.querySelectorAll(".chip"), function (c) {
      c.addEventListener("click", function () {
        state.matrixState = c.getAttribute("data-state-filter");
        renderStateChips();
        renderMatrixTable();
      });
    });
  }

  function visibleBackends() {
    return D.matrix.backends.filter(function (b) { return state.matrixBackends[b.key]; });
  }

  function renderMatrixTable() {
    var table = doc.getElementById("matrixTable");
    var backs = visibleBackends();

    var head = '<thead><tr><th style="min-width:250px">能力</th><th>用例</th>' + backs.map(function (b) {
      return "<th>" + esc(b.label) + '<span class="th-ratio">' + MSTATS[b.key].ok + "/" +
        MSTATS[b.key].total + " 一致</span></th>";
    }).join("") + "</tr></thead>";

    var rows = D.matrix.rows.filter(function (r) {
      if (state.matrixState === "全部") { return true; }
      var states = backs.map(function (b) { return (r.backends[b.key] || {}).state; });
      if (state.matrixState === "仅通过") { return states.every(function (s) { return s === "ok"; }); }
      if (state.matrixState === "含差异") { return states.indexOf("warn") >= 0; }
      return states.indexOf("fail") >= 0;
    });

    var body = rows.map(function (r) {
      var open = state.reasonRow === r.feature;
      var main = '<tr><td class="feature"><button class="row-toggle" type="button" data-row="' +
        esc(r.feature) + '">' + esc(r.feature) + '</button></td><td class="case">' + esc(r.case) + "</td>" +
        backs.map(function (b) {
          var cell = r.backends[b.key] || { state: "unknown", note: "" };
          var lamp = cell.state === "ok" ? "ok" : (cell.state === "warn" ? "warn" : (cell.state === "fail" ? "fail" : "unknown"));
          return '<td><div class="cell"><div class="cell-line"><i class="lamp" data-state="' + lamp +
            '"></i><span class="cell-note">' + esc(cell.note || "—") + "</span></div></div></td>";
        }).join("") + "</tr>";

      if (!open) { return main; }

      var notes = backs.map(function (b) {
        var cell = r.backends[b.key] || {};
        return { label: b.label, reason: cell.reason, note: cell.note, state: cell.state };
      }).filter(function (x) { return x.reason || (x.state && x.state !== "ok"); });

      return main + '<tr class="reason-row"><td colspan="' + (2 + backs.length) +
        '"><ul class="reason-list">' + (notes.length ? notes.map(function (x) {
          return "<li><b>" + esc(x.label) + "</b><span>" + esc(x.reason || x.note || "无记录") + "</span></li>";
        }).join("") : '<li><b>—</b><span>这一行所有可见后端都是「一致」，没有需要解释的缺口。</span></li>') +
        "</ul></td></tr>";
    }).join("");

    table.innerHTML = head + "<tbody>" + body + "</tbody>";

    Array.prototype.forEach.call(table.querySelectorAll(".row-toggle"), function (b) {
      b.addEventListener("click", function () {
        var key = b.getAttribute("data-row");
        state.reasonRow = (state.reasonRow === key) ? null : key;
        renderMatrixTable();
      });
    });
  }

  function renderViolations() {
    var box = doc.getElementById("violations");
    var list = D.matrix.violations || [];
    if (!list.length) {
      box.innerHTML = "<strong>契约违例</strong>本次实测没有违例。";
      return;
    }
    box.innerHTML = "<strong>契约违例 · " + list.length + " 条</strong>" +
      list.map(function (v) { return esc(v); }).join("<br>") +
      '<div style="margin-top:6px;color:var(--faint);font-size:11px">口径：解释器是唯一语义定义；除解释器外的后端只要构建成功，stdout 必须逐字节相同，不一致即记一条违例。</div>';
  }

  function renderCapsTable() {
    var table = doc.getElementById("capsTable");
    var head = "<thead><tr><th>用例文件</th>" + D.caps.backends.map(function (b) {
      return "<th>" + esc(b.label) + "</th>";
    }).join("") + "</tr></thead>";

    var body = D.caps.cases.map(function (c) {
      return '<tr><td class="file">' + esc(c.file) + "</td>" + D.caps.backends.map(function (b) {
        var s = c.statuses[b.key] || { state: "unknown", raw: "" };
        var tone = s.state === "ok" ? "ok" : (s.state === "fail" ? "fail" : "unknown");
        var mark = s.state === "ok" ? "一致" : (s.raw === "unsupported" ? "不支持" : (s.raw || "无记录"));
        return '<td data-state="' + s.state + '" title="' + esc(firstLine(s.note || "")) + '">' +
          '<span class="caps-state"><i class="lamp" data-state="' + tone + '"></i>' + esc(mark) +
          "</span></td>";
      }).join("") + "</tr>";
    }).join("");

    table.innerHTML = head + "<tbody>" + body + "</tbody>";

    doc.getElementById("capsNote").textContent =
      "生成时间 " + (D.caps.generated || "未知") + " · Python " + D.caps.python +
      " · 「不支持」指该后端在构建期就拒绝这条用例；点格子可以把原始报错的首行换到这里。";

    Array.prototype.forEach.call(table.querySelectorAll("td[data-state]"), function (td) {
      td.addEventListener("click", function () {
        var note = td.getAttribute("title");
        if (note) { doc.getElementById("capsNote").textContent = note; }
      });
    });
  }

  /* ---------------- 启动 ---------------- */
  if (/selfcheck/.test(location.search || "")) {
    window.__IMPOR_SELFTEST__ = {
      detectCodes: detectCodes,
      filtered: filtered,
      keyOf: keyOf,
      setFilter: function (f) { state.filter = f; },
      setQuery: function (q) { state.q = q; },
      ITEMS: ITEMS,
      data: D
    };
  }

  renderTopLamps();
  renderRailStats();
  renderFoot();
  renderTypeChips();
  renderCodesIndex();
  renderSearch();
  executeDiagnose();
  route();
})();
