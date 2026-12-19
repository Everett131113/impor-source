/* Impor (I++) — highlight.js 语言定义
 *
 * 用法（浏览器）：
 *   <script src="highlight.min.js"></script>
 *   <script src="impor-hljs.js"></script>
 *   <script>
 *     hljs.registerLanguage('impor', window.imporHLJS);
 *     hljs.highlightAll();   // 或 hljs.highlightElement(document.querySelector('pre code.language-impor'))
 *   </script>
 *
 * 用法（Node / 打包）：
 *   const hljs = require('highlight.js');
 *   hljs.registerLanguage('impor', require('./impor-hljs.js'));
 *   hljs.highlight(code, { language: 'impor' }).value;
 *
 * 依据 Impor 5.17：55 个关键字、141 个内建、`//` 与 `#` 两种行注释。
 */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) {
    module.exports = factory();
  } else {
    root.imporHLJS = factory();
  }
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  var KEYWORDS = [
    'abstract', 'and', 'as', 'assert', 'break', 'case', 'catch', 'class', 'cls',
    'const', 'continue', 'def', 'default', 'elif', 'else', 'elseif', 'exception',
    'exit', 'export', 'false', 'finally', 'for', 'from', 'global', 'if',
    'implements', 'import', 'in', 'interface', 'namespace', 'new', 'nil', 'none',
    'nonlocal', 'not', 'null', 'or', 'override', 'private', 'protected', 'public',
    'raise', 'return', 'sealed', 'set', 'super', 'switch', 'true', 'try', 'until',
    'use', 'var', 'while', 'with', 'yield'
  ].join(' ');

  var BUILTINS = [
    'abs', 'all', 'angle', 'any', 'args', 'arrappend', 'arrcount', 'arrdup',
    'arrfill', 'arrfind', 'arrinsert', 'arrpop', 'arrremove', 'arrrev', 'arrsort',
    'atomic_add', 'atomic_cas', 'atomic_exchange', 'atomic_load', 'atomic_new',
    'atomic_store', 'atomic_sub', 'autogc', 'breakpoint', 'ceil', 'chr', 'clamp',
    'clock', 'cond_new', 'cond_notify', 'cond_notify_all', 'cond_wait',
    'cond_wait_ms', 'cpu_count', 'distance', 'div', 'enumerate', 'exedir',
    'expect', 'ffi_alloc', 'ffi_alloc_str', 'ffi_buffer_size', 'ffi_buffers',
    'ffi_call', 'ffi_open', 'ffi_read_f64', 'ffi_read_i64', 'ffi_read_str',
    'ffi_read_str_at', 'ffi_write_f64', 'ffi_write_i64', 'ffi_write_str',
    'filecat', 'fileexists', 'filelines', 'filelist', 'filemkdir', 'filemv',
    'fileread', 'filesize', 'filewrite', 'filewritebytes', 'filter', 'floor',
    'fps', 'frame', 'gc', 'hash', 'import_path', 'input', 'inputstr', 'int',
    'json_decode', 'json_encode', 'len', 'lerp', 'list', 'lower', 'map', 'max',
    'max_arr', 'mem', 'memstats', 'min', 'min_arr', 'mutex_lock', 'mutex_new',
    'mutex_trylock', 'mutex_unlock', 'now', 'open', 'ord', 'pause', 'print',
    'randi', 'randstr', 'range', 'readln', 'regex_find', 'regex_match',
    'regex_replace', 'reload', 'remap', 'rgb', 'round', 'run_tasks', 'seed',
    'shuffle', 'sign', 'sleep', 'snapshot', 'str', 'strcount', 'strcut', 'strend',
    'strfind', 'strjoin', 'strlines', 'strpad', 'strreplace', 'strsplit',
    'strstart', 'sum_arr', 'system', 'task_status', 'thread_alive', 'thread_id',
    'thread_join', 'thread_spawn', 'to_num', 'to_str', 'trim', 'type', 'type_of',
    'upper', 'vec2', 'wait', 'watch', 'writeln', 'zip'
  ].join(' ');

  return function (hljs) {
    var INTERP = {
      className: 'subst',
      begin: /\{[^{}]*\}/
    };

    return {
      name: 'Impor',
      aliases: ['impor', 'i++'],
      keywords: {
        keyword: KEYWORDS,
        built_in: BUILTINS,
        literal: 'true false none null nil',
        operator: 'and or not have'
      },
      contains: [
        hljs.COMMENT('//', '$'),
        hljs.COMMENT('##', '$'),
        hljs.COMMENT('#', '$'),
        {
          className: 'string',
          begin: /"""/,
          end: /"""/,
          contains: [hljs.BACKSLASH_ESCAPE, INTERP]
        },
        {
          className: 'string',
          begin: /'''/,
          end: /'''/,
          contains: [hljs.BACKSLASH_ESCAPE, INTERP]
        },
        {
          className: 'string',
          begin: /"/,
          end: /"/,
          illegal: /\n/,
          contains: [hljs.BACKSLASH_ESCAPE, INTERP]
        },
        {
          className: 'string',
          begin: /'/,
          end: /'/,
          illegal: /\n/,
          contains: [hljs.BACKSLASH_ESCAPE, INTERP]
        },
        {
          className: 'number',
          begin: /(?<![\w.])\d+\.\d+/
        },
        {
          className: 'number',
          begin: /(?<![\w.])\d+/
        },
        {
          className: 'type',
          begin: /:\s*(int|float|str|bool|list|dict|num|void)\b/,
          returnBegin: true,
          contains: [{ className: 'type', begin: /(int|float|str|bool|list|dict|num|void)/ }]
        },
        {
          className: 'operator',
          begin: /\|>|==|!=|>=|<=|\+=|-=|\*=|\/=|%=/
        }
      ]
    };
  };
});