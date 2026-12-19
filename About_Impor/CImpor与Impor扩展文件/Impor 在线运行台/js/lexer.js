/* Impor 浏览器运行台 —— 词法分析层
 * 以 docs/语言规范.md v3.11.0 为准：支持大括号块与缩进块、行注释 // 与 #、
 * 块注释、三引号、原始字符串、字符串插值、宽容语法层的各类同义 token。
 */
(function (global) {
  'use strict';
  var IM = global.Impor = global.Impor || {};

  var MULTI_OPS = [
    '|>', '**', '==', '!=', '<=', '>=', '+=', '-=', '*=', '/=', '%=',
    '..', ':=', '&&', '||', '<>', '++', '--', '->', '<<', '>>', '***'
  ].sort(function (a, b) { return b.length - a.length; });

  var SINGLE_OPS = '+-*/%<>()[]{}.,:;?!&|^~=@';

  function LexError(msg, line, col) {
    var e = new SyntaxError(msg);
    e.imporName = 'SyntaxError';
    e.line = line;
    e.col = col;
    return e;
  }

  function isIdStart(ch) {
    return /[A-Za-z_]/.test(ch) || ch.charCodeAt(0) > 127;
  }
  function isIdPart(ch) {
    return /[A-Za-z0-9_]/.test(ch) || ch.charCodeAt(0) > 127;
  }

  function tokenize(src) {
    src = String(src == null ? '' : src).replace(/\r\n?/g, '\n');
    var out = [];
    var i = 0, n = src.length, line = 1, col = 1;
    var indents = [0];
    var paren = 0;
    var brace = 0;
    var lineStart = true;

    function push(t, v, l, c) {
      out.push({ t: t, v: v, line: l, col: c });
    }

    while (i < n) {
      if (lineStart) {
        if (paren > 0 || brace > 0) {
          while (i < n && (src[i] === ' ' || src[i] === '\t')) { i++; col++; }
          lineStart = false;
          continue;
        }
        var j = i, width = 0, sawSpace = false;
        while (j < n) {
          if (src[j] === ' ') { width++; j++; }
          else if (src[j] === '\t') { width += 4; j++; }
          else break;
        }
        var blank = (j >= n || src[j] === '\n');
        var commentOnly = false;
        if (!blank && (src[j] === '#' || (src[j] === '/' && src[j + 1] === '/'))) commentOnly = true;
        if (blank || commentOnly) {
          // 空行 / 纯注释行：整行吞掉，不产生缩进与换行 token
          while (j < n && src[j] !== '\n') j++;
          if (j < n) { j++; line++; }
          i = j; col = 1; lineStart = true;
          continue;
        }
        if (width > indents[indents.length - 1]) {
          indents.push(width);
          push('indent', '', line, 1);
        } else {
          while (indents.length > 1 && width < indents[indents.length - 1]) {
            indents.pop();
            push('dedent', '', line, 1);
          }
          if (width > indents[indents.length - 1]) {
            indents.push(width);
            push('indent', '', line, 1);
          }
        }
        i = j;
        col = 1 + width;
        lineStart = false;
      }

      var ch = src[i];

      if (ch === ' ' || ch === '\t') { i++; col++; continue; }

      if (ch === '\n') {
        if (paren === 0) { push('nl', '\n', line, col); }
        i++; line++; col = 1; lineStart = true;
        continue;
      }

      if (ch === '#' || (ch === '/' && src[i + 1] === '/')) {
        while (i < n && src[i] !== '\n') { i++; col++; }
        continue;
      }

      if (ch === '/' && src[i + 1] === '*') {
        var end = src.indexOf('*/', i + 2);
        if (end < 0) throw LexError('块注释未闭合：缺少 */', line, col);
        var chunk = src.slice(i, end + 2);
        var nlCount = chunk.split('\n').length - 1;
        if (nlCount > 0) { line += nlCount; col = (chunk.length - chunk.lastIndexOf('\n')) ; }
        else { col += chunk.length; }
        i = end + 2;
        continue;
      }

      // 字符串：r"..."、"..."、'...'、"""..."""、'''...'''
      var raw = false;
      if ((ch === 'r' || ch === 'R') && (src[i + 1] === '"' || src[i + 1] === "'")) {
        raw = true;
        i++; col++;
        ch = src[i];
      }
      if (ch === '"' || ch === "'") {
        var quote = ch;
        var triple = src.substr(i, 3) === quote + quote + quote;
        var startLine = line, startCol = col;
        var body = '';
        if (triple) {
          i += 3; col += 3;
          var close = src.indexOf(quote + quote + quote, i);
          if (close < 0) throw LexError('三引号字符串未闭合', startLine, startCol);
          body = src.slice(i, close);
          var seg = body.split('\n');
          if (seg.length > 1) { line += seg.length - 1; col = seg[seg.length - 1].length + 1; }
          else { col += body.length; }
          i = close + 3; col += 3;
        } else {
          i++; col++;
          var closed = false;
          while (i < n) {
            var c = src[i];
            if (c === '\\') {
              var nx = src[i + 1];
              if (raw) {
                body += '\\' + (nx === undefined ? '' : nx);
                i += 2; col += 2;
                continue;
              }
              if (nx === 'n') body += '\n';
              else if (nx === 't') body += '\t';
              else if (nx === 'r') body += '\r';
              else if (nx === '0') body += '\0';
              else if (nx === '\\') body += '\\';
              else if (nx === '"') body += '"';
              else if (nx === "'") body += "'";
              else if (nx === '{') body += '\uE000';
              else if (nx === '}') body += '\uE001';
              else if (nx === '\n') { line++; }
              else body += '\\' + nx;
              i += 2; col += 2;
              continue;
            }
            if (c === quote) { closed = true; i++; col++; break; }
            if (c === '\n') { throw LexError('字符串未闭合（缺少结束引号 ' + quote + '）', startLine, startCol); }
            body += c; i++; col++;
          }
          if (!closed) throw LexError('字符串未闭合', startLine, startCol);
        }
        push('str', body, startLine, startCol);
        continue;
      }

      if (/[0-9]/.test(ch) || (ch === '.' && /[0-9]/.test(src[i + 1] || ''))) {
        var numStart = i, startC = col, isFloat = false;
        while (i < n && (/[0-9]/.test(src[i]) || src[i] === '_')) { i++; col++; }
        if (src[i] === '.' && src[i + 1] === '.') {
          // 区间运算符 ..，不是小数点
        } else if (src[i] === '.' && /[0-9]/.test(src[i + 1] || '')) {
          isFloat = true; i++; col++;
          while (i < n && /[0-9]/.test(src[i])) { i++; col++; }
        } else if (src[i] === '.' && !/[A-Za-z_(]/.test(src[i + 1] || '') && !/[A-Za-z_(]/.test(src[i - 1] || '')) {
          isFloat = true; i++; col++;
        }
        if (src[i] === 'e' || src[i] === 'E') {
          var save = i;
          i++; col++;
          if (src[i] === '+' || src[i] === '-') { i++; col++; }
          if (/[0-9]/.test(src[i] || '')) {
            isFloat = true;
            while (i < n && /[0-9]/.test(src[i])) { i++; col++; }
          } else { i = save; col = startC + (save - numStart); }
        }
        var rawNum = src.slice(numStart, i).replace(/_/g, '');
        push('num', { v: Number(rawNum), f: isFloat }, line, startC);
        continue;
      }

      if (isIdStart(ch)) {
        var idStart = i, idC = col;
        while (i < n && isIdPart(src[i])) { i++; col++; }
        push('name', src.slice(idStart, i), line, idC);
        continue;
      }

      var matched = null;
      for (var k = 0; k < MULTI_OPS.length; k++) {
        if (src.substr(i, MULTI_OPS[k].length) === MULTI_OPS[k]) { matched = MULTI_OPS[k]; break; }
      }
      if (matched) {
        push('op', matched, line, col);
        i += matched.length; col += matched.length;
        continue;
      }

      if (SINGLE_OPS.indexOf(ch) >= 0) {
        if (ch === '(' || ch === '[') paren++;
        else if (ch === ')' || ch === ']') paren = Math.max(0, paren - 1);
        else if (ch === '{') brace++;
        else if (ch === '}') brace = Math.max(0, brace - 1);
        push('op', ch, line, col);
        i++; col++;
        continue;
      }

      throw LexError("无法识别的字符 '" + ch + "'", line, col);
    }

    if (out.length && out[out.length - 1].t !== 'nl') push('nl', '\n', line, col);
    while (indents.length > 1) { indents.pop(); push('dedent', '', line, col); }
    push('eof', '', line, col);
    return out;
  }

  IM.tokenize = tokenize;
  IM.LexError = LexError;
})(typeof window !== 'undefined' ? window : globalThis);
