/* 运行台页面逻辑 */
(function () {
  'use strict';
  var IM = window.Impor;
  var EXAMPLES = window.IMPOR_EXAMPLES || [];

  var editor = document.getElementById('editor');
  var highlight = document.getElementById('highlight');
  var gutter = document.getElementById('gutter');
  var output = document.getElementById('output');
  var errWrap = document.getElementById('errWrap');
  var emptyHint = document.getElementById('emptyHint');
  var runMeta = document.getElementById('runMeta');
  var runState = document.getElementById('runState');
  var runTime = document.getElementById('runTime');
  var engineChip = document.getElementById('engineChip');
  var engineText = document.getElementById('engineText');
  var listEl = document.getElementById('exampleList');
  var fileName = document.getElementById('fileName');
  var cursorInfo = document.getElementById('cursorInfo');
  var statLines = document.getElementById('statLines');
  var statChars = document.getElementById('statChars');
  var btnRun = document.getElementById('btnRun');

  var KEYWORDS = {
    'var': 1, 'set': 1, 'const': 1, 'if': 1, 'else': 1, 'elif': 1, 'elseif': 1, 'unless': 1,
    'then': 1, 'while': 1, 'loop': 1, 'for': 1, 'in': 1, 'of': 1, 'each': 1, 'do': 1, 'until': 1,
    'func': 1, 'def': 1, 'return': 1, 'break': 1, 'continue': 1, 'class': 1, 'struct': 1,
    'enum': 1, 'exception': 1, 'try': 1, 'catch': 1, 'finally': 1, 'raise': 1, 'throw': 1,
    'match': 1, 'switch': 1, 'case': 1, 'default': 1, 'import': 1, 'from': 1, 'use': 1,
    'export': 1, 'as': 1, 'defer': 1, 'new': 1, 'self': 1, 'this': 1, 'super': 1,
    'global': 1, 'nonlocal': 1, 'and': 1, 'or': 1, 'not': 1, 'assert': 1, 'pass': 1, 'exit': 1,
    'true': 1, 'false': 1, 'none': 1, 'null': 1, 'print': 1
  };
  var BUILTINS = {
    'len': 1, 'str': 1, 'int': 1, 'float': 1, 'bool': 1, 'type': 1, 'to_str': 1, 'range': 1,
    'div': 1, 'strcut': 1, 'arrfill': 1, 'expect': 1, 'json_encode': 1, 'json_decode': 1,
    'vec2': 1, 'rgb': 1, 'mem': 1, 'gc': 1, 'abs': 1, 'min': 1, 'max': 1, 'sum': 1,
    'keys': 1, 'values': 1, 'items': 1, 'push': 1, 'pop': 1, 'sort': 1, 'now': 1
  };

  var state = { id: EXAMPLES.length ? EXAMPLES[0].id : 'main', code: '', timer: null };

  // ---------- 高亮 ----------
  function esc(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }

  function highlightCode(src) {
    var out = '';
    var re = /("""[\s\S]*?"""|"(?:[^"\\\n]|\\.)*")|(\/\/[^\n]*|#[^\n]*|\/\*[\s\S]*?\*\/)|(\d+(?:\.\d+)?)|([A-Za-z_$\u4e00-\u9fa5][A-Za-z0-9_$\u4e00-\u9fa5]*)/g;
    var last = 0, m;
    while ((m = re.exec(src)) !== null) {
      if (m.index > last) out += esc(src.slice(last, m.index));
      var text = m[0];
      var cls = '';
      if (m[1]) cls = 'tk-s';
      else if (m[2]) cls = 'tk-c';
      else if (m[3]) cls = 'tk-n';
      else if (m[4]) {
        if (KEYWORDS[text]) cls = 'tk-k';
        else if (BUILTINS[text]) cls = 'tk-b';
        else cls = 'tk-p';
      }
      out += cls ? '<span class="' + cls + '">' + esc(text) + '</span>' : esc(text);
      last = m.index + text.length;
    }
    out += esc(src.slice(last));
    if (src.endsWith('\n')) out += ' ';
    return out;
  }

  function lineCount(src) {
    return src.split('\n').length;
  }

  function lineHeightPx() {
    var cs = window.getComputedStyle(editor);
    var lh = parseFloat(cs.lineHeight);
    if (isNaN(lh)) lh = parseFloat(cs.fontSize) * 1.7;
    return lh;
  }

  function render() {
    var src = editor.value;
    highlight.innerHTML = highlightCode(src);
    var lines = lineCount(src);
    var lh = lineHeightPx();
    var buf = [];
    for (var i = 1; i <= lines; i++) buf.push('<span class="ln" style="height:' + lh + 'px">' + i + '</span>');
    gutter.innerHTML = buf.join('');
    statLines.textContent = lines + ' 行';
    statChars.textContent = src.length + ' 字符';
    syncScroll();
  }

  function syncScroll() {
    highlight.scrollTop = editor.scrollTop;
    highlight.scrollLeft = editor.scrollLeft;
    gutter.scrollTop = editor.scrollTop;
  }

  function updateCursor() {
    var pos = editor.selectionStart;
    var before = editor.value.slice(0, pos);
    var line = before.split('\n').length;
    var col = pos - before.lastIndexOf('\n');
    cursorInfo.textContent = '行 ' + line + ' · 列 ' + col;
    var lns = gutter.children;
    for (var i = 0; i < lns.length; i++) lns[i].classList.toggle('hl', i + 1 === line);
  }

  // ---------- 示例库 ----------
  function buildList() {
    var groups = {};
    EXAMPLES.forEach(function (e) { (groups[e.group] = groups[e.group] || []).push(e); });
    var html = '';
    Object.keys(groups).forEach(function (g) {
      html += '<div class="ex-group">' + esc(g) + '</div>';
      groups[g].forEach(function (e) {
        html += '<button class="ex-item' + (e.id === state.id ? ' active' : '') + '" data-id="' + e.id + '">' +
          '<span class="t">' + esc(e.title) + '</span>' +
          '<span class="d">' + esc(e.desc) + '</span></button>';
      });
    });
    listEl.innerHTML = html;
    document.getElementById('exCount').textContent = EXAMPLES.length + ' SCRIPTS';
    Array.prototype.forEach.call(listEl.querySelectorAll('.ex-item'), function (btn) {
      btn.addEventListener('click', function () {
        loadExample(btn.getAttribute('data-id'), true);
        Array.prototype.forEach.call(listEl.querySelectorAll('.ex-item'), function (b) { b.classList.remove('active'); });
        btn.classList.add('active');
      });
    });
  }

  function currentExample() {
    for (var i = 0; i < EXAMPLES.length; i++) if (EXAMPLES[i].id === state.id) return EXAMPLES[i];
    return EXAMPLES[0] || null;
  }

  function loadExample(id, resetCode) {
    var ex = null;
    for (var i = 0; i < EXAMPLES.length; i++) if (EXAMPLES[i].id === id) ex = EXAMPLES[i];
    if (!ex) return;
    state.id = id;
    fileName.textContent = ex.id + '.impor';
    if (resetCode || !editor.value) editor.value = ex.code;
    render();
    updateCursor();
    persist();
  }

  // ---------- 持久化 ----------
  function persist() {
    try {
      localStorage.setItem('impor-desk', JSON.stringify({ id: state.id, code: editor.value, at: Date.now() }));
    } catch (e) { /* 忽略隐私模式下的失败 */ }
  }

  function restore() {
    var first = EXAMPLES[0] || { id: 'main', code: '' };
    var raw = null;
    try { raw = localStorage.getItem('impor-desk'); } catch (e) { raw = null; }
    if (raw) {
      try {
        var d = JSON.parse(raw);
        if (d && typeof d.code === 'string' && d.code.length) {
          state.id = d.id || first.id;
          editor.value = d.code;
          fileName.textContent = state.id + '.impor';
          render();
          updateCursor();
          return;
        }
      } catch (e) { /* 损坏则回落 */ }
    }
    state.id = first.id;
    editor.value = first.code;
    fileName.textContent = first.id + '.impor';
    render();
    updateCursor();
  }

  // ---------- 运行 ----------
  function setEngine(mode, text) {
    engineChip.classList.remove('busy', 'err');
    if (mode === 'busy') engineChip.classList.add('busy');
    if (mode === 'err') engineChip.classList.add('err');
    engineText.textContent = text;
  }

  function formatMs(ms) {
    if (ms < 1) return '<1 ms';
    if (ms < 1000) return ms.toFixed(1) + ' ms';
    return (ms / 1000).toFixed(2) + ' s';
  }

  function renderError(e, src) {
    var name = e.imporName || e.name || 'Error';
    var msg = e.msg || e.message || String(e);
    var line = e.line || (e.stack && e.stack.length ? e.stack[e.stack.length - 1].line : 0);
    var lines = src.split('\n');
    var excerpt = '';
    if (line && lines[line - 1] !== undefined) {
      var from = Math.max(1, line - 1), to = Math.min(lines.length, line + 1);
      for (var i = from; i <= to; i++) {
        var no = String(i);
        while (no.length < 3) no = ' ' + no;
        var body = esc(lines[i - 1]);
        excerpt += (i === line ? '<span class="hit">' : '') + no + ' │ ' + body + (i === line ? '</span>' : '') + '\n';
      }
    }
    errWrap.innerHTML =
      '<div class="err-block">' +
        '<div class="head"><span>' + esc(name) + '</span>' + (line ? '<span class="ln">第 ' + line + ' 行</span>' : '') + '</div>' +
        '<div class="msg">' + esc(msg) + '</div>' +
        (excerpt ? '<div class="src">' + excerpt + '</div>' : '') +
      '</div>';
  }

  function run() {
    var src = editor.value;
    if (!src.trim()) {
      setEngine('err', '没有源码');
      output.innerHTML = '<span class="sys">编辑器是空的。先选一个示例或写几行代码。</span>';
      emptyHint.hidden = true;
      return;
    }
    btnRun.disabled = true;
    setEngine('busy', '运行中');
    errWrap.innerHTML = '';
    emptyHint.hidden = true;
    runMeta.classList.remove('ok', 'err');
    runState.textContent = '运行中';
    runTime.textContent = '—';
    output.innerHTML = '';

    setTimeout(function () {
      var t0 = performance.now();
      var res = null, err = null;
      try {
        res = IM.runSource(src, { maxMs: 4000, maxSteps: 60000000 });
      } catch (e) {
        err = e;
      }
      var elapsed = performance.now() - t0;
      btnRun.disabled = false;

      if (err) {
        var isRuntime = !!err.imporName && err.imporName !== 'SyntaxError';
        setEngine('err', isRuntime ? '运行出错' : '语法错误');
        runMeta.classList.add('err');
        runState.textContent = '失败';
        runTime.textContent = formatMs(elapsed);
        output.innerHTML = '<span class="sys">运行中断，未产生输出。</span>';
        renderError(err, src);
        return;
      }

      setEngine('', '内核就绪');
      runMeta.classList.add('ok');
      runState.textContent = '运行完成';
      runTime.textContent = formatMs(elapsed) + ' · ' + (res.steps || 0).toLocaleString() + ' 步';
      var text = res.out || '';
      if (!text.length) {
        output.innerHTML = '<span class="sys">脚本执行完毕，没有产生输出（没有 print）。</span>';
      } else {
        output.textContent = text;
      }
      if (res.exitCode) {
        output.textContent += '\n[进程以 exit(' + res.exitCode + ') 结束]';
      }
    }, 30);
  }

  // ---------- 交互 ----------
  editor.addEventListener('input', function () {
    render();
    updateCursor();
    clearTimeout(state.timer);
    state.timer = setTimeout(persist, 400);
  });
  editor.addEventListener('scroll', syncScroll);
  editor.addEventListener('click', updateCursor);
  editor.addEventListener('keyup', updateCursor);

  editor.addEventListener('keydown', function (ev) {
    if ((ev.ctrlKey || ev.metaKey) && ev.key === 'Enter') {
      ev.preventDefault();
      run();
      return;
    }
    if (ev.key === 'Tab') {
      ev.preventDefault();
      var s = editor.selectionStart, e = editor.selectionEnd;
      var v = editor.value;
      editor.value = v.slice(0, s) + '  ' + v.slice(e);
      editor.selectionStart = editor.selectionEnd = s + 2;
      render();
      persist();
      return;
    }
    if (ev.key === 'Enter') {
      var pos = editor.selectionStart;
      var v2 = editor.value;
      var lineStart = v2.lastIndexOf('\n', pos - 1) + 1;
      var indent = v2.slice(lineStart, pos).match(/^[ \t]*/)[0];
      ev.preventDefault();
      editor.value = v2.slice(0, pos) + '\n' + indent + v2.slice(editor.selectionEnd);
      var np = pos + 1 + indent.length;
      editor.selectionStart = editor.selectionEnd = np;
      render();
      updateCursor();
      persist();
    }
  });

  btnRun.addEventListener('click', run);

  document.getElementById('btnReset').addEventListener('click', function () {
    var ex = currentExample();
    if (!ex) return;
    editor.value = ex.code;
    render();
    updateCursor();
    persist();
    setEngine('', '内核就绪');
  });

  document.getElementById('btnCopy').addEventListener('click', function () {
    var btn = this;
    var done = function () {
      var old = btn.textContent;
      btn.textContent = '已复制';
      setTimeout(function () { btn.textContent = old; }, 1200);
    };
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(editor.value).then(done, done);
    } else {
      editor.select();
      document.execCommand('copy');
      done();
    }
  });

  document.getElementById('btnDownload').addEventListener('click', function () {
    var blob = new Blob([editor.value], { type: 'text/plain;charset=utf-8' });
    var url = URL.createObjectURL(blob);
    var a = document.createElement('a');
    a.href = url;
    a.download = 'main.impor';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    setTimeout(function () { URL.revokeObjectURL(url); }, 3000);
  });

  // 视图切换
  var tabs = document.querySelectorAll('.ctab');
  Array.prototype.forEach.call(tabs, function (tab) {
    tab.addEventListener('click', function () {
      var view = tab.getAttribute('data-view');
      Array.prototype.forEach.call(tabs, function (t) { t.classList.toggle('active', t === tab); });
      ['out', 'diag', 'help'].forEach(function (v) {
        document.getElementById('view-' + v).hidden = v !== view;
      });
      if (view === 'out') syncScroll();
    });
  });

  if (location.hash === '#help') {
    var helpTab = document.querySelector('.ctab[data-view="help"]');
    if (helpTab) helpTab.click();
  }

  // 启动
  buildList();
  restore();
  window.addEventListener('resize', function () { render(); });
  setEngine('', '内核就绪');
})();
