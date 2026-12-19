window.IMPOR_DATA = {
 "meta": {
  "version": "5.6.0",
  "obligation": "冻结公开面；半年内不删除、不改义。变更必须修改本文件并提交 docs/rfc/NNNN-*.md。",
  "caps_generated": "2026-11-26T20:10:32",
  "counts": {
   "keywords": 55,
   "builtins": 141,
   "std": 37,
   "cli": 37,
   "errors": 29,
   "entries": 196
  }
 },
 "keywords": [
  "abstract",
  "and",
  "as",
  "assert",
  "break",
  "case",
  "catch",
  "class",
  "cls",
  "const",
  "continue",
  "def",
  "default",
  "elif",
  "else",
  "elseif",
  "exception",
  "exit",
  "export",
  "false",
  "finally",
  "for",
  "from",
  "global",
  "if",
  "implements",
  "import",
  "in",
  "interface",
  "namespace",
  "new",
  "nil",
  "none",
  "nonlocal",
  "not",
  "null",
  "or",
  "override",
  "private",
  "protected",
  "public",
  "raise",
  "return",
  "sealed",
  "set",
  "super",
  "switch",
  "true",
  "try",
  "until",
  "use",
  "var",
  "while",
  "with",
  "yield"
 ],
 "builtins": {
  "runtime": [
   "all",
   "angle",
   "any",
   "args",
   "arrappend",
   "arrcount",
   "arrdup",
   "arrfill",
   "arrfind",
   "arrinsert",
   "arrpop",
   "arrremove",
   "arrrev",
   "arrsort",
   "atomic_add",
   "atomic_cas",
   "atomic_exchange",
   "atomic_load",
   "atomic_new",
   "atomic_store",
   "atomic_sub",
   "breakpoint",
   "ceil",
   "chr",
   "clamp",
   "clock",
   "cond_new",
   "cond_notify",
   "cond_notify_all",
   "cond_wait",
   "cond_wait_ms",
   "cpu_count",
   "distance",
   "div",
   "enumerate",
   "exedir",
   "exit",
   "expect",
   "ffi_call",
   "ffi_open",
   "filecat",
   "fileexists",
   "filelines",
   "filelist",
   "filemkdir",
   "filemv",
   "fileread",
   "filewrite",
   "filter",
   "floor",
   "fps",
   "frame",
   "hash",
   "import_path",
   "inputstr",
   "json_decode",
   "json_encode",
   "lerp",
   "lower",
   "map",
   "max_arr",
   "min_arr",
   "mutex_lock",
   "mutex_new",
   "mutex_trylock",
   "mutex_unlock",
   "now",
   "open",
   "ord",
   "pause",
   "randi",
   "randstr",
   "range",
   "readln",
   "regex_match",
   "remap",
   "rgb",
   "round",
   "seed",
   "shuffle",
   "sign",
   "sleep",
   "snapshot",
   "strcount",
   "strcut",
   "strend",
   "strfind",
   "strjoin",
   "strlines",
   "strpad",
   "strreplace",
   "strsplit",
   "strstart",
   "sum_arr",
   "thread_alive",
   "thread_id",
   "thread_join",
   "thread_spawn",
   "to_num",
   "to_str",
   "trim",
   "type",
   "type_of",
   "upper",
   "vec2",
   "wait",
   "watch",
   "writeln",
   "zip"
  ],
  "host": [
   "abs",
   "input",
   "int",
   "len",
   "list",
   "max",
   "min",
   "print",
   "str"
  ],
  "interpreter_only": [
   "autogc",
   "ffi_alloc",
   "ffi_alloc_str",
   "ffi_buffer_size",
   "ffi_buffers",
   "ffi_read_f64",
   "ffi_read_i64",
   "ffi_read_str",
   "ffi_read_str_at",
   "ffi_write_f64",
   "ffi_write_i64",
   "ffi_write_str",
   "filesize",
   "filewritebytes",
   "gc",
   "mem",
   "memstats",
   "regex_find",
   "regex_replace",
   "reload",
   "run_tasks",
   "system",
   "task_status"
  ]
 },
 "builtinDocs": {
  "exit": "exit(code)：带退出码结束进程；裸 exit 仍由语法层处理。",
  "expect": "v4.2：表驱动断言。失败时给出期望/实际值，便于定位哪一行用例。",
  "abs": "abs(x)：绝对值（v2.13，C 后端已支持，保持双后端一致）。",
  "div": "div(a, b)：整数除法，向下取整（对齐 C 后端 rt_div；除零报错，v2.16）。",
  "min": "min(a, b, ...)：取最小值（v2.13）。",
  "max": "max(a, b, ...)：取最大值（v2.13）。",
  "strfind": "strfind(s, sub, start=0)：返回子串首次出现的字符下标，找不到返回 -1。",
  "strlines": "strlines(s)：按",
  "filelines": "filelines(path)：读文件并按行切分；读完不保留整块文本。",
  "strreplace": "strreplace(s, old, new)：一次扫描替换全部子串，避免逐字符拼接。",
  "strsplit": "strsplit(s[, sep[, maxsplit]])：按分隔符切串；无分隔符按连续空白切。",
  "strcount": "strcount(s, sub)：子串出现次数（不重叠）。",
  "strstart": "strstart(s, prefix)：是否以 prefix 开头。",
  "strend": "strend(s, suffix)：是否以 suffix 结尾。",
  "arrinsert": "arrinsert(arr, i, v)：在位置 i 插入，返回新数组。",
  "arrremove": "arrremove(arr, v)：删除首个等于 v 的元素，返回新数组；不存在报错。",
  "arrsort": "arrsort(arr[, reverse])：排序后的新数组，不改原数组。",
  "arrcount": "arrcount(arr, v)：等于 v 的元素个数。",
  "round": "round(x[, n])：四舍六入五成双；不带 n 返回整数。",
  "floor": "floor(x)：向下取整。",
  "ceil": "ceil(x)：向上取整。",
  "any": "any(arr)：任一元素为真返回 true。",
  "all": "all(arr)：全部元素为真返回 true。",
  "map": "map(fn, arr)：对每个元素调用 fn，收集结果。",
  "filter": "filter(fn, arr)：保留 fn(x) 为真的元素。",
  "zip": "zip(a, b, ...)：按位置组合，长度取最短。",
  "enumerate": "enumerate(arr)：每项变成 [下标, 值]。",
  "fileread": "fileread(path)：读取整个文本文件返回字符串（v2.14，自举工具链）。",
  "filewrite": "filewrite(path, content)：覆盖写入文本文件（v2.14，自举工具链）。",
  "filewritebytes": "filewritebytes(path, 表)：把 0-255 的整数序列按字节写入文件。",
  "system": "system(cmd)：执行外部命令，返回退出码（v2.14，自举工具链）。",
  "mem": "mem()：打印并返回当前内存摘要。",
  "memstats": "memstats()：返回内存统计字典（alloc/peak/live/collections/...）。",
  "gc": "gc()：手动触发一次回收，返回被回收的循环对象数。",
  "autogc": "autogc([limit])：查询/设置自动回收阈值（0 关闭）。",
  "filelist": "filelist(dir)：返回目录下的文件名数组（不含 . 和 ..）。",
  "filemkdir": "filemkdir(dir)：创建目录，已存在则忽略。",
  "fileexists": "fileexists(path)：路径存在返回 true。",
  "filesize": "filesize(path)：返回文件字节数；目录返回 0。",
  "exedir": "exedir()：当前程序所在目录；供自举编译器定位随包运行时。",
  "json_encode": "json_encode(v)：把 Impor 值序列化为 JSON 字符串。",
  "json_decode": "json_decode(s)：把 JSON 字符串解析为 Impor 值。",
  "regex_match": "regex_match(s, pat)：整串匹配返回 bool。",
  "regex_find": "regex_find(s, pat)：返回全部匹配子串数组。",
  "regex_replace": "regex_replace(s, pat, repl)：替换全部匹配。",
  "run_tasks": "run_tasks([t1, t2])：按顺序运行协程任务，返回结果数组。",
  "task_status": "task_status(t)：返回 new/done。",
  "ffi_open": "ffi_open(\"libs/mylib.dll\")：加载允许清单内的原生库，返回库句柄名。",
  "ffi_alloc": "ffi_alloc(n)：分配 n 字节受控缓冲区，返回 token；运行时托管，自动释放。",
  "ffi_alloc_str": "ffi_alloc_str(s)：分配以 NUL 结尾的 UTF-8 C 字符串缓冲区，返回 token。",
  "ffi_read_str_at": "ffi_read_str_at(addr)：读取原生侧返回的 char* 地址（v3.10）。",
  "ffi_call": "ffi_call(handle, \"func\", [args], \"int|float|str|bool|ptr|addr|cstr|void\", [types], \"stdcall\"?)。"
 },
 "cli": [
  {
   "name": "bench",
   "usage": "impor bench",
   "desc": "性能基准：解释器 vs C 后端原生 exe，输出耗时与加速比。"
  },
  {
   "name": "bench-spec",
   "usage": "impor bench-spec FILE.impor [--runs N] [--json]",
   "desc": "规格实测：exe 体积 / 冷启动均值 / 常驻内存 / 构建耗时。"
  },
  {
   "name": "build",
   "usage": "impor build FILE.impor [-o OUT.exe] [--cc auto|tcc|gcc|<路径>] [-O0..-O3] [--quiet]",
   "desc": "C 后端编译（语法子集，可选路径）：Impor → C → gcc -O2（找不到 x86_64 gcc 时用内置 tcc）。"
  },
  {
   "name": "check",
   "usage": "impor check FILE",
   "desc": "语法检查（解析并报告错误，不执行）。"
  },
  {
   "name": "check-fmt",
   "usage": "impor check-fmt FILE",
   "desc": "检查是否已格式化（CI 可用，未格式化返回 1）。"
  },
  {
   "name": "check-imports",
   "usage": "impor check-imports FILE",
   "desc": "静态检查全部导入：缺失模块、循环导入。"
  },
  {
   "name": "check-int",
   "usage": "",
   "desc": ""
  },
  {
   "name": "check-types",
   "usage": "impor check-types FILE... [--json] [--strict-types]",
   "desc": "语义层类型检查（4.7 新增）：算术混型、int64 字面量越界、"
  },
  {
   "name": "compile",
   "usage": "impor compile FILE [-o OUT] [--exe]",
   "desc": "开发兼容：Impor → Python（仅用于本地调试，不是发布路径）。发布用 impor run / 便携版，或用 impor build 的 C 子集。"
  },
  {
   "name": "conformance",
   "usage": "",
   "desc": ""
  },
  {
   "name": "dap",
   "usage": "impor dap",
   "desc": "启动 DAP 调试适配器（stdio，供 VS Code 调试协议接入断点/单步/调用栈）。"
  },
  {
   "name": "demo",
   "usage": "impor demo [名字]",
   "desc": "列出内置示例；impor demo 名字 一键运行（snake 为图形窗口）。"
  },
  {
   "name": "doc",
   "usage": "impor doc FILE [-o OUT.md]",
   "desc": "从 `##` 文档注释生成 Markdown API 文档（v3.5）。"
  },
  {
   "name": "doctor",
   "usage": "",
   "desc": ""
  },
  {
   "name": "env",
   "usage": "impor env",
   "desc": "环境诊断：版本/平台/C 编译器/tcc/自举状态/缓存目录。"
  },
  {
   "name": "explain",
   "usage": "impor explain [E1001|ZeroDivisionError]",
   "desc": "解释错误码：为什么发生、怎么修、最小示例；不带参数列出全部错误码。"
  },
  {
   "name": "fmt",
   "usage": "impor fmt FILE [-o OUT] [--indent N] [--max-line N] / impor fmt --check FILE",
   "desc": "格式化 Impor 源码；读取 impor.toml [fmt] 配置（indent_width/max_line_length）。"
  },
  {
   "name": "ir",
   "usage": "impor ir FILE [--run] [--stats] [-o OUT]",
   "desc": "打印中端表示（三地址 IR，4.4 新增）：Lex → Parse → Semantic → IR 之后的结果。"
  },
  {
   "name": "lint",
   "usage": "impor lint FILE [--style|--readability] [--fix]",
   "desc": "静态检查：未定义变量、未使用变量/导入、不可达代码、参数数量不匹配。"
  },
  {
   "name": "list-modules",
   "usage": "impor list-modules",
   "desc": "列出当前可发现模块（含包）。"
  },
  {
   "name": "lsp",
   "usage": "impor lsp [ROOT]",
   "desc": "启动 LSP 语言服务器（stdio JSON-RPC，供 VS Code 等编辑器接入）。"
  },
  {
   "name": "mem",
   "usage": "impor mem [FILE]",
   "desc": "自动内存管理概览（无参数）或运行脚本并输出运行前后内存变化、分配/峰值/回收统计。"
  },
  {
   "name": "migrate-cn",
   "usage": "",
   "desc": ""
  },
  {
   "name": "new",
   "usage": "impor new NAME [--template script|lib|game]",
   "desc": "生成项目模板（默认 script）。"
  },
  {
   "name": "pkg",
   "usage": "impor pkg init|install|remove|list|search|lock|check|upgrade|registry ...",
   "desc": "包管理器：本地目录 / git / 私有源；install --frozen 按 impor.lock 还原并校验哈希；"
  },
  {
   "name": "release-check",
   "usage": "",
   "desc": ""
  },
  {
   "name": "reload",
   "usage": "impor reload MODNAME",
   "desc": "重新加载模块（开发调试用）。"
  },
  {
   "name": "repl",
   "usage": "impor repl",
   "desc": "启动交互式 REPL（历史持久化到 ~/.impor_history）。"
  },
  {
   "name": "run",
   "usage": "impor run [--native] [--cc gcc|tcc] [-O0..-O3] FILE [参数...]",
   "desc": "运行 Impor 脚本（FILE 省略为 repl）。"
  },
  {
   "name": "run-dbg",
   "usage": "impor run-dbg FILE [参数...]",
   "desc": "交互式调试：n 步过 / s 步入 / o 步出 / c 继续 /"
  },
  {
   "name": "serve",
   "usage": "",
   "desc": ""
  },
  {
   "name": "stability",
   "usage": "impor stability [--limits] [--strict] [--json] [--quiet]",
   "desc": "稳定性自检：死循环/卡死/刷屏/巨型分配/内存累积/无限递归/除零，"
  },
  {
   "name": "syntax",
   "usage": "impor syntax [关键字|内建] [--search 词] [--json]",
   "desc": "语法查询：意思 / 使用格式 / 程序例子 / 例子说明；覆盖全部关键字与常用内建函数。"
  },
  {
   "name": "sys-check",
   "usage": "",
   "desc": ""
  },
  {
   "name": "teach",
   "usage": "",
   "desc": ""
  },
  {
   "name": "test",
   "usage": "impor test [目录|文件] [--filter 关键字] [--no-isolate] [--keep]",
   "desc": "运行单元测试：默认扫描 tests/ 下文件名含 test 的 .impor 文件，"
  },
  {
   "name": "wasm",
   "usage": "impor wasm FILE.impor [-o OUT.wasm] [--html OUT.html]",
   "desc": "第二后端：直接编成 WebAssembly（手写二进制，无 LLVM/无 C 工具链）。"
  }
 ],
 "std": [
  {
   "name": "algo",
   "summary": "std/algo.impor — Impor (I++) 内置标准库：排序与查找（v3.9）",
   "funcs": [
    {
     "name": "sorted",
     "params": "lst"
    },
    {
     "name": "sorted_desc",
     "params": "lst"
    },
    {
     "name": "index_of",
     "params": "lst, target"
    },
    {
     "name": "bsearch",
     "params": "lst, target"
    },
    {
     "name": "min_index",
     "params": "lst"
    },
    {
     "name": "max_index",
     "params": "lst"
    }
   ],
   "lines": 109
  },
  {
   "name": "atomic",
   "summary": "std/atomic.impor — 原子量（64 位整数）与互斥锁的薄封装",
   "funcs": [
    {
     "name": "counter",
     "params": "start"
    },
    {
     "name": "load",
     "params": "a"
    },
    {
     "name": "store",
     "params": "a, v"
    },
    {
     "name": "add",
     "params": "a, n"
    },
    {
     "name": "sub",
     "params": "a, n"
    },
    {
     "name": "exchange",
     "params": "a, v"
    },
    {
     "name": "cas",
     "params": "a, expect, new_value"
    },
    {
     "name": "lock",
     "params": ""
    },
    {
     "name": "enter",
     "params": "m"
    },
    {
     "name": "leave",
     "params": "m"
    },
    {
     "name": "try_enter",
     "params": "m"
    },
    {
     "name": "with_lock",
     "params": "m, fn"
    }
   ],
   "lines": 71
  },
  {
   "name": "bench",
   "summary": "std/bench.impor — 计时工具（clock() 走宿主单调时钟，三端有映射）",
   "funcs": [
    {
     "name": "now_ms",
     "params": ""
    },
    {
     "name": "elapsed_ms",
     "params": "t0"
    },
    {
     "name": "time_once",
     "params": "f"
    },
    {
     "name": "time_repeat",
     "params": "f, n"
    },
    {
     "name": "report",
     "params": "name, ms"
    }
   ],
   "lines": 41
  },
  {
   "name": "cache",
   "summary": "std/cache.impor — 有容量上限的字典缓存（FIFO 淘汰，不是 LRU）",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "new_cache",
     "params": "cap"
    },
    {
     "name": "put",
     "params": "c, k, v"
    },
    {
     "name": "get",
     "params": "c, k, fallback"
    },
    {
     "name": "has",
     "params": "c, k"
    },
    {
     "name": "drop",
     "params": "c, k"
    },
    {
     "name": "size",
     "params": "c"
    }
   ],
   "lines": 81
  },
  {
   "name": "channel",
   "summary": "std/channel.impor — 通道（v4.3.1：条件变量版）",
   "funcs": [
    {
     "name": "make",
     "params": "cap"
    },
    {
     "name": "size",
     "params": "c"
    },
    {
     "name": "is_closed",
     "params": "c"
    },
    {
     "name": "close",
     "params": "c"
    },
    {
     "name": "empty",
     "params": ""
    },
    {
     "name": "is_empty",
     "params": "v"
    },
    {
     "name": "send",
     "params": "c, v"
    },
    {
     "name": "try_recv",
     "params": "c"
    },
    {
     "name": "recv",
     "params": "c"
    },
    {
     "name": "recv_timeout",
     "params": "c, ms"
    },
    {
     "name": "drain",
     "params": "c"
    },
    {
     "name": "stats",
     "params": "c"
    },
    {
     "name": "select",
     "params": "chans, ms"
    },
    {
     "name": "select_now",
     "params": "chans"
    }
   ],
   "lines": 200
  },
  {
   "name": "cli",
   "summary": "std/cli.impor — 命令行参数解析（不做子命令注册，只做参数归类）",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "parse",
     "params": "argv, value_flags"
    },
    {
     "name": "contains_of",
     "params": "lst, v"
    },
    {
     "name": "flag",
     "params": "res, name, fallback"
    },
    {
     "name": "has",
     "params": "res, name"
    },
    {
     "name": "positional",
     "params": "res"
    }
   ],
   "lines": 75
  },
  {
   "name": "collections",
   "summary": "std/collections.impor — Impor (I++) 内置标准库：集合工具（高阶函数）",
   "funcs": [
    {
     "name": "map",
     "params": "lst, fn"
    },
    {
     "name": "filter",
     "params": "lst, fn"
    },
    {
     "name": "reduce",
     "params": "lst, fn, init"
    },
    {
     "name": "reverse",
     "params": "lst"
    },
    {
     "name": "contains",
     "params": "lst, x"
    },
    {
     "name": "count",
     "params": "lst, x"
    },
    {
     "name": "uniq",
     "params": "lst"
    },
    {
     "name": "first",
     "params": "lst"
    },
    {
     "name": "last",
     "params": "lst"
    },
    {
     "name": "find",
     "params": "lst, fn"
    },
    {
     "name": "find_index",
     "params": "lst, fn"
    },
    {
     "name": "take",
     "params": "lst, n"
    },
    {
     "name": "drop",
     "params": "lst, n"
    },
    {
     "name": "flatten",
     "params": "lst"
    }
   ],
   "lines": 154
  },
  {
   "name": "color",
   "summary": "std/color.impor — ANSI 颜色（只在支持的终端上有效；不检测 TERM）",
   "funcs": [
    {
     "name": "wrap",
     "params": "code, s"
    },
    {
     "name": "red",
     "params": "s"
    },
    {
     "name": "green",
     "params": "s"
    },
    {
     "name": "yellow",
     "params": "s"
    },
    {
     "name": "blue",
     "params": "s"
    },
    {
     "name": "bold",
     "params": "s"
    }
   ],
   "lines": 32
  },
  {
   "name": "config",
   "summary": "std/config.impor — 键值配置解析（ini 风格子集，纯 Impor）",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "parse",
     "params": "text"
    },
    {
     "name": "lines_of",
     "params": "text"
    },
    {
     "name": "get",
     "params": "cfg, key, fallback"
    },
    {
     "name": "get_int",
     "params": "cfg, key, fallback"
    },
    {
     "name": "require",
     "params": "cfg, key"
    },
    {
     "name": "merge",
     "params": "base, extra"
    },
    {
     "name": "keys_of",
     "params": "cfg"
    }
   ],
   "lines": 104
  },
  {
   "name": "csv",
   "summary": "std/csv.impor — 极简 CSV（逗号分隔，无引号转义）",
   "funcs": [
    {
     "name": "parse_line",
     "params": "line"
    },
    {
     "name": "parse",
     "params": "text"
    },
    {
     "name": "join_row",
     "params": "row"
    },
    {
     "name": "stringify",
     "params": "rows"
    },
    {
     "name": "column",
     "params": "rows, index"
    }
   ],
   "lines": 51
  },
  {
   "name": "diff",
   "summary": "std/diff.impor — 逐行差异（LCS 求最长公共子序列，输出 -/+ 行）",
   "funcs": [
    {
     "name": "lines_of",
     "params": "text"
    },
    {
     "name": "diff",
     "params": "a_text, b_text"
    }
   ],
   "lines": 63
  },
  {
   "name": "encoding",
   "summary": "std/encoding.impor — base64 / hex / URL 编码（纯 Impor，不用位运算以外的特性）",
   "funcs": [
    {
     "name": "base64_encode",
     "params": "s"
    },
    {
     "name": "base64_decode",
     "params": "s"
    },
    {
     "name": "to_hex",
     "params": "s"
    },
    {
     "name": "from_hex",
     "params": "h"
    },
    {
     "name": "url_encode",
     "params": "s"
    }
   ],
   "lines": 170
  },
  {
   "name": "fs",
   "summary": "std/fs.impor — 文件读写与目录操作",
   "funcs": [
    {
     "name": "read",
     "params": "path"
    },
    {
     "name": "write",
     "params": "path, text"
    },
    {
     "name": "exists",
     "params": "path"
    },
    {
     "name": "list",
     "params": "dir"
    },
    {
     "name": "mkdir",
     "params": "dir"
    },
    {
     "name": "move",
     "params": "old_path, new_path"
    },
    {
     "name": "size",
     "params": "path"
    },
    {
     "name": "read_json",
     "params": "path"
    },
    {
     "name": "write_json",
     "params": "path, value"
    }
   ],
   "lines": 51
  },
  {
   "name": "http",
   "summary": "",
   "funcs": [],
   "lines": 185
  },
  {
   "name": "image",
   "summary": "",
   "funcs": [],
   "lines": 141
  },
  {
   "name": "json",
   "summary": "std/json.impor — JSON 解析与序列化（运行时内建 json_encode/json_decode 的封装）",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "parse",
     "params": "text"
    },
    {
     "name": "stringify",
     "params": "value"
    },
    {
     "name": "try_parse",
     "params": "text"
    },
    {
     "name": "is_valid",
     "params": "text"
    },
    {
     "name": "get",
     "params": "obj, key, fallback"
    },
    {
     "name": "keys_of",
     "params": "obj"
    },
    {
     "name": "has",
     "params": "obj, key"
    },
    {
     "name": "array_len",
     "params": "obj"
    },
    {
     "name": "merge",
     "params": "a, b"
    }
   ],
   "lines": 88
  },
  {
   "name": "log",
   "summary": "std/log.impor — 分级日志（纯 Impor，三端一致）",
   "funcs": [
    {
     "name": "set_level",
     "params": "n"
    },
    {
     "name": "set_name",
     "params": "s"
    },
    {
     "name": "level_name",
     "params": "n"
    },
    {
     "name": "emit",
     "params": "n, msg"
    },
    {
     "name": "debug",
     "params": "msg"
    },
    {
     "name": "info",
     "params": "msg"
    },
    {
     "name": "warn",
     "params": "msg"
    },
    {
     "name": "error",
     "params": "msg"
    }
   ],
   "lines": 65
  },
  {
   "name": "mathx",
   "summary": "std/mathx.impor — Impor (I++) 内置标准库：数学工具（纯 Impor 实现）",
   "funcs": [
    {
     "name": "gcd",
     "params": "a, b"
    },
    {
     "name": "lcm",
     "params": "a, b"
    },
    {
     "name": "fact",
     "params": "n"
    },
    {
     "name": "fib",
     "params": "n"
    },
    {
     "name": "is_prime",
     "params": "n"
    },
    {
     "name": "sum",
     "params": "lst"
    },
    {
     "name": "avg",
     "params": "lst"
    },
    {
     "name": "min_of",
     "params": "lst"
    },
    {
     "name": "max_of",
     "params": "lst"
    }
   ],
   "lines": 115
  },
  {
   "name": "metrics",
   "summary": "std/metrics.impor — 进程内指标登记（counter / gauge / 直方图摘要）",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "reset",
     "params": ""
    },
    {
     "name": "inc",
     "params": "name, delta"
    },
    {
     "name": "counter",
     "params": "name"
    },
    {
     "name": "gauge",
     "params": "name, v"
    },
    {
     "name": "gauge_value",
     "params": "name"
    },
    {
     "name": "observe",
     "params": "name, v"
    },
    {
     "name": "samples",
     "params": "name"
    },
    {
     "name": "summarize",
     "params": "name"
    },
    {
     "name": "dump",
     "params": ""
    }
   ],
   "lines": 110
  },
  {
   "name": "path",
   "summary": "std/path.impor — 跨平台路径拼接与拆分（解释器 / C 后端同一套实现）",
   "funcs": [
    {
     "name": "norm",
     "params": "p"
    },
    {
     "name": "is_abs",
     "params": "p"
    },
    {
     "name": "join",
     "params": "a, b"
    },
    {
     "name": "basename",
     "params": "p"
    },
    {
     "name": "dirname",
     "params": "p"
    },
    {
     "name": "ext",
     "params": "p"
    },
    {
     "name": "stem",
     "params": "p"
    }
   ],
   "lines": 107
  },
  {
   "name": "pool",
   "summary": "std/pool.impor — 线程池（v4.3）",
   "funcs": [
    {
     "name": "new_pool",
     "params": "n"
    },
    {
     "name": "make_worker",
     "params": "kid"
    },
    {
     "name": "work",
     "params": "kid"
    },
    {
     "name": "submit",
     "params": "p, job"
    },
    {
     "name": "pending",
     "params": "p"
    },
    {
     "name": "shutdown",
     "params": "p"
    }
   ],
   "lines": 86
  },
  {
   "name": "process",
   "summary": "std/process.impor — 调外部命令（走 system()，只拿退出码，不抓输出）",
   "funcs": [
    {
     "name": "run",
     "params": "cmd"
    },
    {
     "name": "ok",
     "params": "cmd"
    },
    {
     "name": "run_or_fail",
     "params": "cmd"
    }
   ],
   "lines": 19
  },
  {
   "name": "random",
   "summary": "std/random.impor — 随机数工具（复用内置 randi / randstr / seed）",
   "funcs": [
    {
     "name": "between",
     "params": "lo, hi"
    },
    {
     "name": "choice",
     "params": "lst"
    },
    {
     "name": "shuffled",
     "params": "lst"
    },
    {
     "name": "pick",
     "params": "lst, n"
    },
    {
     "name": "token",
     "params": "n"
    }
   ],
   "lines": 41
  },
  {
   "name": "regex",
   "summary": "std/regex.impor — 正则封装（底层是运行时内建 regex_match/find/replace）",
   "funcs": [
    {
     "name": "is_match",
     "params": "pattern, text"
    },
    {
     "name": "find_all",
     "params": "pattern, text"
    },
    {
     "name": "find_first",
     "params": "pattern, text"
    },
    {
     "name": "replace_all",
     "params": "pattern, repl, text"
    },
    {
     "name": "count",
     "params": "pattern, text"
    },
    {
     "name": "contains",
     "params": "pattern, text"
    }
   ],
   "lines": 37
  },
  {
   "name": "semver",
   "summary": "std/semver.impor — 语义化版本解析与比较（不处理 build metadata 的排序）",
   "funcs": [
    {
     "name": "parse",
     "params": "v"
    },
    {
     "name": "split_on",
     "params": "s, sep"
    },
    {
     "name": "compare",
     "params": "a, b"
    },
    {
     "name": "ge",
     "params": "a, b"
    },
    {
     "name": "satisfies",
     "params": "a, b"
    }
   ],
   "lines": 82
  },
  {
   "name": "sort",
   "summary": "std/sort.impor — 排序与查找（纯 Impor 实现，不改动入参）",
   "funcs": [
    {
     "name": "sort",
     "params": "lst"
    },
    {
     "name": "sort_by",
     "params": "lst, before"
    },
    {
     "name": "search",
     "params": "lst, value"
    },
    {
     "name": "is_sorted",
     "params": "lst"
    }
   ],
   "lines": 74
  },
  {
   "name": "stats",
   "summary": "std/stats.impor — 统计工具（纯算术，纯 Impor 实现，三端一致）",
   "funcs": [
    {
     "name": "mean",
     "params": "lst"
    },
    {
     "name": "median",
     "params": "lst"
    },
    {
     "name": "variance",
     "params": "lst"
    },
    {
     "name": "stddev",
     "params": "lst"
    },
    {
     "name": "sqrt",
     "params": "x"
    },
    {
     "name": "mode",
     "params": "lst"
    },
    {
     "name": "percentile",
     "params": "lst, p"
    },
    {
     "name": "sort_numbers",
     "params": "lst"
    }
   ],
   "lines": 131
  },
  {
   "name": "sync",
   "summary": "std/sync.impor — 锁与条件变量（v4.3.1）",
   "funcs": [
    {
     "name": "make_lock",
     "params": ""
    },
    {
     "name": "lock",
     "params": "h"
    },
    {
     "name": "unlock",
     "params": "h"
    },
    {
     "name": "try_lock",
     "params": "h"
    },
    {
     "name": "make_cond",
     "params": ""
    },
    {
     "name": "wait",
     "params": "cond, h"
    },
    {
     "name": "wait_ms",
     "params": "cond, h, ms"
    },
    {
     "name": "notify",
     "params": "cond"
    },
    {
     "name": "notify_all",
     "params": "cond"
    }
   ],
   "lines": 64
  },
  {
   "name": "table",
   "summary": "std/table.impor — 把二维数据渲染成对齐的纯文本表（终端/日志用）",
   "funcs": [
    {
     "name": "render",
     "params": "headers, rows"
    },
    {
     "name": "repeat_str",
     "params": "ch, n"
    }
   ],
   "lines": 66
  },
  {
   "name": "template",
   "summary": "std/template.impor — 极简模板渲染：把 ${key} 换成 data[key]",
   "funcs": [
    {
     "name": "has_key",
     "params": "d, k"
    },
    {
     "name": "render",
     "params": "tpl, data"
    },
    {
     "name": "render_strict",
     "params": "tpl, data, fail_on_missing"
    }
   ],
   "lines": 57
  },
  {
   "name": "test",
   "summary": "std/test.impor — 断言与用例计数（给 examples 和 CI 用，不依赖 pytest）",
   "funcs": [
    {
     "name": "reset",
     "params": ""
    },
    {
     "name": "ok",
     "params": "cond, name"
    },
    {
     "name": "eq",
     "params": "actual, expected, name"
    },
    {
     "name": "ne",
     "params": "actual, unexpected, name"
    },
    {
     "name": "truthy",
     "params": "v, name"
    },
    {
     "name": "falsy",
     "params": "v, name"
    },
    {
     "name": "nearly",
     "params": "actual, expected, eps, name"
    },
    {
     "name": "failure_count",
     "params": ""
    },
    {
     "name": "summary",
     "params": ""
    }
   ],
   "lines": 75
  },
  {
   "name": "text",
   "summary": "std/text.impor — Impor (I++) 内置标准库：文本工具",
   "funcs": [
    {
     "name": "split",
     "params": "s, sep"
    },
    {
     "name": "join",
     "params": "parts, sep"
    },
    {
     "name": "trim",
     "params": "s"
    },
    {
     "name": "upper",
     "params": "s"
    },
    {
     "name": "lower",
     "params": "s"
    },
    {
     "name": "replace",
     "params": "s, old, replacement"
    },
    {
     "name": "contains",
     "params": "s, sub"
    },
    {
     "name": "starts_with",
     "params": "s, pre"
    },
    {
     "name": "ends_with",
     "params": "s, suf"
    },
    {
     "name": "char_at",
     "params": "s, i"
    },
    {
     "name": "substring",
     "params": "s, start, end"
    },
    {
     "name": "repeat",
     "params": "s, n"
    },
    {
     "name": "pad_left",
     "params": "s, width, ch"
    },
    {
     "name": "pad_right",
     "params": "s, width, ch"
    },
    {
     "name": "index_of",
     "params": "s, sub"
    },
    {
     "name": "count_sub",
     "params": "s, sub"
    },
    {
     "name": "split_lines",
     "params": "s"
    },
    {
     "name": "is_blank",
     "params": "s"
    }
   ],
   "lines": 184
  },
  {
   "name": "thread",
   "summary": "std/thread.impor — 线程工具：起线程、等结果、并行 map（纯 Impor + 内建）",
   "funcs": [
    {
     "name": "spawn",
     "params": "fn"
    },
    {
     "name": "join",
     "params": "handle"
    },
    {
     "name": "alive",
     "params": "handle"
    },
    {
     "name": "current",
     "params": ""
    },
    {
     "name": "cpus",
     "params": ""
    },
    {
     "name": "map_parallel",
     "params": "lst, fn"
    },
    {
     "name": "make_item_job",
     "params": "fn, item"
    },
    {
     "name": "range_parallel",
     "params": "total, n, fn"
    },
    {
     "name": "make_range_job",
     "params": "fn, start, end"
    }
   ],
   "lines": 91
  },
  {
   "name": "time",
   "summary": "std/time.impor — 时间格式化与时长换算（底层 clock()/now()）",
   "funcs": [
    {
     "name": "ms",
     "params": ""
    },
    {
     "name": "seconds",
     "params": ""
    },
    {
     "name": "since",
     "params": "t0"
    },
    {
     "name": "human",
     "params": "ms_value"
    },
    {
     "name": "pad2",
     "params": "n"
    }
   ],
   "lines": 45
  },
  {
   "name": "units",
   "summary": "std/units.impor — 可读化的字节/时长格式化",
   "funcs": [
    {
     "name": "human_bytes",
     "params": "n"
    },
    {
     "name": "human_ms",
     "params": "ms"
    },
    {
     "name": "percent",
     "params": "part, whole"
    }
   ],
   "lines": 36
  },
  {
   "name": "uuid",
   "summary": "std/uuid.impor — UUID v4（随机源是宿主 randi，不承诺密码学强度）",
   "funcs": [
    {
     "name": "hex_digit",
     "params": "n"
    },
    {
     "name": "v4",
     "params": ""
    },
    {
     "name": "short",
     "params": ""
    }
   ],
   "lines": 33
  },
  {
   "name": "validate",
   "summary": "std/validate.impor — 常见输入校验（纯字符串判定，返回布尔）",
   "funcs": [
    {
     "name": "is_digit",
     "params": "s"
    },
    {
     "name": "is_int",
     "params": "s"
    },
    {
     "name": "is_number",
     "params": "s"
    },
    {
     "name": "is_alpha",
     "params": "s"
    },
    {
     "name": "in_range",
     "params": "v, lo, hi"
    },
    {
     "name": "is_email",
     "params": "s"
    },
    {
     "name": "not_empty",
     "params": "s"
    }
   ],
   "lines": 94
  }
 ],
 "errorCodes": {
  "AllocLimit": "E1024",
  "AssertionError": "E1007",
  "AttributeError": "E1006",
  "ConstError": "E1009",
  "ContractError": "E1014",
  "ImportError": "E1010",
  "IndexError": "E1003",
  "KeyError": "E1004",
  "MemoryError": "E1013",
  "MemoryLimit": "E1022",
  "ModuleNotFound": "E1015",
  "NameError": "E1008",
  "OutputLimit": "E1023",
  "OverflowError": "E1012",
  "RecursionDeep": "E1011",
  "RecursionError": "E1011",
  "RuntimeError": "E1099",
  "StepLimit": "E1020",
  "TimeLimit": "E1021",
  "TypeError": "E1002",
  "ValueError": "E1005",
  "ZeroDivisionError": "E1001"
 },
 "syntaxCodes": {
  "E2001": "未实现的关键字",
  "E2002": "无法解析的记号 / 期望其他记号",
  "E2003": "表达式缺失",
  "E2004": "括号、引号或代码块未闭合",
  "E2005": "缩进层级不一致",
  "E2006": "赋值左侧不可写",
  "E2007": "默认参数 / 变参写法不支持",
  "E2099": "其他语法错误"
 },
 "errors": [
  {
   "code": "E1001",
   "anchor": "docs/errors.md#E1001",
   "kind": "运行错误",
   "name": "ZeroDivisionError",
   "title": "除数为 0",
   "trigger": "`10 / 0`",
   "why": "除数是 0，数学上没有定义，运行无法继续。",
   "fix": "在除法前判断除数（if b != 0 { ... }），或先检查数据来源是否可能为 0。",
   "example": "var x = 10 / 0"
  },
  {
   "code": "E1002",
   "anchor": "docs/errors.md#E1002",
   "kind": "运行错误",
   "name": "TypeError",
   "title": "类型不匹配",
   "trigger": "`1 + \"a\"`",
   "why": "操作数的类型不匹配；Impor 不做隐式类型转换。",
   "fix": "用 str() / num() / int() / float() 显式转换后再运算，或修正其中一个操作数。",
   "example": "var x = 1 + \"a\""
  },
  {
   "code": "E1003",
   "anchor": "docs/errors.md#E1003",
   "kind": "运行错误",
   "name": "IndexError",
   "title": "下标越界",
   "trigger": "`a[5]`（`a` 只有 2 项）",
   "why": "下标超出了容器的有效范围（Impor 下标从 0 开始，-1 表示最后一项）。",
   "fix": "先用 len(容器) 检查边界，或改用 for x in 容器 / range(len(容器)) 遍历。",
   "example": "var a = [1, 2]\nprint(a[5])"
  },
  {
   "code": "E1004",
   "anchor": "docs/errors.md#E1004",
   "kind": "运行错误",
   "name": "KeyError",
   "title": "字典键不存在",
   "trigger": "`d[\"b\"]`",
   "why": "Impor 执行到这一步时遇到了未预期的情况。",
   "fix": "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。",
   "example": "var d = {\"a\": 1}\nprint(d[\"b\"])"
  },
  {
   "code": "E1005",
   "anchor": "docs/errors.md#E1005",
   "kind": "运行错误",
   "name": "ValueError",
   "title": "值不合法",
   "trigger": "`num(\"abc\")`",
   "why": "传入了无法转换成目标类型的值，或内容不符合该函数的取值范围。",
   "fix": "检查输入是否为合法数字 / JSON / 正则；转换前先判断空串和非法字符，不要直接假定输入可信。",
   "example": "print(num(\"abc\"))"
  },
  {
   "code": "E1006",
   "anchor": "docs/errors.md#E1006",
   "kind": "运行错误",
   "name": "AttributeError",
   "title": "属性/方法不存在",
   "trigger": "`1.nope`",
   "why": "这个对象 / 类 / 实例上没有该属性。",
   "fix": "检查属性名拼写；实例属性要在 __init__ 里先赋值，再去读取。",
   "example": "var x = 1\nprint(x.nope)"
  },
  {
   "code": "E1007",
   "anchor": "docs/errors.md#E1007",
   "kind": "运行错误",
   "name": "AssertionError",
   "title": "断言失败",
   "trigger": "`expect(1, 2)`",
   "why": "assert 后面的条件求值为 false，说明代码假设不成立。",
   "fix": "检查断言的前置条件，必要时在断言前打印相关变量，确认哪一步和预期不一致。",
   "example": "expect(1, 2, \"one\")"
  },
  {
   "code": "E1008",
   "anchor": "docs/errors.md#E1008",
   "kind": "运行错误",
   "name": "NameError",
   "title": "名字未定义",
   "trigger": "`print(nope)`",
   "why": "Impor 不做隐式全局：名字必须先用 var / const / def / import 声明，之后才能使用。",
   "fix": "先用 var x = ... 声明，或用 import 引入；同时检查拼写与大小写是否一致。",
   "example": "print(nope)"
  },
  {
   "code": "E1009",
   "anchor": "docs/errors.md#E1009",
   "kind": "运行错误",
   "name": "ConstError",
   "title": "修改了 const",
   "trigger": "`const A = 1; A = 2`",
   "why": "const 声明的名字是只读的，再次赋值会破坏它的不变式。",
   "fix": "确实需要修改就把它声明成 var；否则把赋值改成对另一个变量的计算。",
   "example": "const A = 1\nA = 2"
  },
  {
   "code": "E1010",
   "anchor": "docs/errors.md#E1010",
   "kind": "运行错误",
   "name": "ImportError",
   "title": "模块/名字导入失败",
   "trigger": "`import no_such_mod`",
   "why": "导入的名字在模块搜索路径里找不到对应的文件或包。",
   "fix": "确认文件名（含 .impor 后缀）与相对路径正确；可用 impor list-modules 查看当前可发现的模块。",
   "example": "import no_such_mod"
  },
  {
   "code": "E1011",
   "anchor": "docs/errors.md#E1011",
   "kind": "运行错误",
   "name": "RecursionError",
   "title": "递归过深",
   "trigger": "无终止条件的递归",
   "why": "Impor 执行到这一步时遇到了未预期的情况。",
   "fix": "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。",
   "example": "def f()\n    return f()\nf()"
  },
  {
   "code": "E1012",
   "anchor": "docs/errors.md#E1012",
   "kind": "运行错误",
   "name": "OverflowError",
   "title": "整数溢出",
   "trigger": "超过 64 位有符号范围",
   "why": "交付层把整数固定为 int64（−9223372036854775808 ~ 9223372036854775807）。加减乘越界时报错中止，而不是像 C 那样静默回绕成一个错误的值。",
   "fix": "缩小数值范围，或把大数拆成多步并检查边界；确实需要任意精度时用 `impor run 脚本.impor --big`（C 产物按 int64 编译，不提供大整数）。",
   "example": "var x = 9223372036854775807 + 1"
  },
  {
   "code": "E1013",
   "anchor": "docs/errors.md#E1013",
   "kind": "运行错误",
   "name": "MemoryError",
   "title": "内存不足",
   "trigger": "一次申请超大列表",
   "why": "Impor 执行到这一步时遇到了未预期的情况。",
   "fix": "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。",
   "example": "var a = list(1000000000)"
  },
  {
   "code": "E1014",
   "anchor": "docs/errors.md#E1014",
   "kind": "运行错误",
   "name": "ContractError",
   "title": "接口契约不满足",
   "trigger": "`implements` 后缺方法",
   "why": "类声明了 implements，但接口要求的方法在类（含基类）里找不到。",
   "fix": "补齐接口里列出的方法，或从 implements 列表里移除该接口；只声明不实现现在会直接报错。",
   "example": "interface S { def area() { return 0 } }\nclass A implements S { }"
  },
  {
   "code": "E1015",
   "anchor": "docs/errors.md#E1015",
   "kind": "运行错误",
   "name": "ModuleNotFound",
   "title": "模块文件不存在",
   "trigger": "`import no_such_mod`，且错误对象是 ModuleNotFound",
   "why": "导入的名字在模块搜索路径里找不到对应的文件或包。",
   "fix": "确认文件名（含 .impor 后缀）与相对路径正确；可用 impor list-modules 查看当前可发现的模块。",
   "example": "import no_such_mod"
  },
  {
   "code": "E1020",
   "anchor": "docs/errors.md#E1020",
   "kind": "资源闸门（仅 --stable）",
   "name": "StepLimit",
   "title": "语句条数超预算",
   "trigger": "`while true` 空转　示例：var i = 0\nwhile true\n    set i = i + 1",
   "fix": "加终止条件；确需长任务用 `--max-steps` 放宽",
   "why": "执行预算在真正分配或写出之前判定，超出预算即以该码退出。",
   "example": "var i = 0\nwhile true\n    set i = i + 1"
  },
  {
   "code": "E1021",
   "anchor": "docs/errors.md#E1021",
   "kind": "资源闸门（仅 --stable）",
   "name": "TimeLimit",
   "title": "执行时间超预算",
   "trigger": "`sleep` 卡住、外调不返回　示例：while true\n    sleep(1)",
   "fix": "缩短等待或拆分；用 `--max-seconds` 放宽",
   "why": "执行预算在真正分配或写出之前判定，超出预算即以该码退出。",
   "example": "while true\n    sleep(1)"
  },
  {
   "code": "E1022",
   "anchor": "docs/errors.md#E1022",
   "kind": "资源闸门（仅 --stable）",
   "name": "MemoryLimit",
   "title": "内存超预算",
   "trigger": "循环里不停 `arrappend` 大数组　示例：var keep = list()\nwhile true\n    arrappend(keep, arrfill(400000, 0))",
   "fix": "流式处理、及时释放；用 `--max-memory` 放宽",
   "why": "执行预算在真正分配或写出之前判定，超出预算即以该码退出。",
   "example": "var keep = list()\nwhile true\n    arrappend(keep, arrfill(400000, 0))"
  },
  {
   "code": "E1023",
   "anchor": "docs/errors.md#E1023",
   "kind": "资源闸门（仅 --stable）",
   "name": "OutputLimit",
   "title": "输出超预算",
   "trigger": "循环里 `print` 刷屏　示例：while true\n    print(1)",
   "fix": "改条件打印或写文件；用 `--max-output` 放宽",
   "why": "执行预算在真正分配或写出之前判定，超出预算即以该码退出。",
   "example": "while true\n    print(1)"
  },
  {
   "code": "E1024",
   "anchor": "docs/errors.md#E1024",
   "kind": "资源闸门（仅 --stable）",
   "name": "AllocLimit",
   "title": "单次分配超预算",
   "trigger": "`arrfill(50000000, 0)`、`\"x\" * n`　示例：var a = arrfill(50000000, 0)",
   "fix": "分批分配；用 `--max-alloc` 放宽",
   "why": "执行预算在真正分配或写出之前判定，超出预算即以该码退出。",
   "example": "var a = arrfill(50000000, 0)"
  },
  {
   "code": "E1099",
   "anchor": "docs/errors.md#E1099",
   "kind": "运行错误",
   "name": "RuntimeError",
   "title": "未分类运行错误",
   "trigger": "其他运行时错误",
   "why": "Impor 执行到这一步时遇到了未预期的情况。",
   "fix": "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。",
   "example": "print(1)"
  },
  {
   "code": "E2001",
   "anchor": "docs/errors.md#E2001",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "未实现的关键字",
   "trigger": "`async def f()`、`await g()`、`defer print(\"d\")`",
   "fix": "删除该写法；`defer` 只支持 `defer { ... }`",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2002",
   "anchor": "docs/errors.md#E2002",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "无法解析的记号 / 期望其他记号",
   "trigger": "漏逗号、括号错位、关键字拼错",
   "fix": "按提示补齐记号",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2003",
   "anchor": "docs/errors.md#E2003",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "表达式缺失",
   "trigger": "`var x =` 后直接换行",
   "fix": "`var x = 0`",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2004",
   "anchor": "docs/errors.md#E2004",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "括号、引号或代码块未闭合",
   "trigger": "少 `}`、`)` 或结束引号",
   "fix": "补齐闭合符",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2005",
   "anchor": "docs/errors.md#E2005",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "缩进层级不一致",
   "trigger": "空格与 Tab 混用",
   "fix": "同一代码块统一 4 空格",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2006",
   "anchor": "docs/errors.md#E2006",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "赋值左侧不可写",
   "trigger": "`1 = x`",
   "fix": "左边写变量、下标或属性",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2007",
   "anchor": "docs/errors.md#E2007",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "默认参数 / 变参写法不支持",
   "trigger": "`func f(x = 1)`",
   "fix": "在函数体内给默认值，或调用处显式传参",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  },
  {
   "code": "E2099",
   "anchor": "docs/errors.md#E2099",
   "kind": "语法 / 编译期",
   "name": "SyntaxError",
   "title": "其他语法错误",
   "trigger": "未分类的解析失败",
   "fix": "看「修复」一行的具体建议",
   "why": "语法在编译期被拒绝；Impor 不会静默忽略不支持的写法。",
   "example": ""
  }
 ],
 "entries": [
  {
   "name": "var",
   "kind": "关键字",
   "meaning": "声明一个变量并赋值。",
   "format": "var 名字 = 值",
   "example": "var name = \"Impor\"\nprint(name)",
   "explain": "`var name = \"Impor\"` 创建变量 name；`print(name)` 输出变量里的值，所以输出 `Impor`。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "set",
   "kind": "关键字",
   "meaning": "给已有变量或对象属性赋值。",
   "format": "set 名字 = 值  /  set self.属性 = 值",
   "example": "var a = 1\nset a = 2\nprint(a)",
   "explain": "`var a = 1` 先创建 a；`set a = 2` 改写 a；print 输出 2。`set` 不创建新变量，变量不存在会报错。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "const",
   "kind": "关键字",
   "meaning": "声明只读常量，之后不能再用 set 改写。",
   "format": "const 名字 = 值",
   "example": "const PI = 3.14\nprint(PI)",
   "explain": "`const PI = 3.14` 创建只读常量；print 输出 3.14。若再写 `set PI = 3` 会报错。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "if",
   "kind": "关键字",
   "meaning": "条件为真时执行缩进块。",
   "format": "if 条件:\n    语句",
   "example": "var a = 1\nif a > 0:\n    print(\"正数\")",
   "explain": "a 是 1，`a > 0` 为真，所以执行缩进里的 print，输出 `正数`；条件为假时整块跳过。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "else",
   "kind": "关键字",
   "meaning": "if 条件不成立时执行。",
   "format": "if 条件:\n    语句\nelse:\n    语句",
   "example": "var a = 0\nif a > 0:\n    print(\"正\")\nelse:\n    print(\"非正\")",
   "explain": "a 为 0，`a > 0` 不成立，跳过 if 块，进入 else，输出 `非正`。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "elseif",
   "kind": "关键字",
   "meaning": "多分支条件：前面的 if/elseif 都不成立时再判断。",
   "format": "elseif 条件:\n    语句",
   "example": "var n = 2\nif n == 1:\n    print(\"一\")\nelseif n == 2:\n    print(\"二\")\nelse:\n    print(\"其他\")",
   "explain": "n 为 2；第一个条件 n == 1 不成立，第二个 elseif n == 2 成立，输出 `二`。elif 是 elseif 的别名。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "elif",
   "kind": "关键字",
   "meaning": "多分支条件：前面的 if/elseif 都不成立时再判断。",
   "format": "elseif 条件:\n    语句",
   "example": "var n = 2\nif n == 1:\n    print(\"一\")\nelseif n == 2:\n    print(\"二\")\nelse:\n    print(\"其他\")",
   "explain": "n 为 2；第一个条件 n == 1 不成立，第二个 elseif n == 2 成立，输出 `二`。elif 是 elseif 的别名。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "while",
   "kind": "关键字",
   "meaning": "条件为真时反复执行。",
   "format": "while 条件:\n    语句",
   "example": "var i = 0\nwhile i < 3:\n    print(i)\n    set i = i + 1",
   "explain": "i 从 0 开始；每轮先判断 i < 3，成立就打印并加 1。输出 0、1、2；i 到 3 时条件不成立，循环结束。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "until",
   "kind": "关键字",
   "meaning": "do-until 循环的结束条件：先执行一次，条件为真时停止。",
   "format": "do {\n    语句\n} until 条件",
   "example": "var i = 0\ndo {\n    print(i)\n    set i = i + 1\n} until i >= 3",
   "explain": "先执行一次循环体，打印 0、i 变 1；再判断 i >= 3。重复到 i 为 3 时停止，所以输出 0、1、2。until 不能单独当 while 用。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "for",
   "kind": "关键字",
   "meaning": "遍历区间或数组。",
   "format": "for 变量 in 序列:\n    语句",
   "example": "for i in 0..3:\n    print(i)",
   "explain": "`0..3` 是范围；i 依次取 0、1、2，每取一次执行 print，输出 0、1、2。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "in",
   "kind": "关键字",
   "meaning": "for 循环里连接变量和序列。",
   "format": "for 变量 in 序列:",
   "example": "for ch in [\"a\", \"b\"]:\n    print(ch)",
   "explain": "ch 依次取数组里的 a、b，print 分别输出 a 和 b。in 也可以换成 of。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "break",
   "kind": "关键字",
   "meaning": "立即跳出当前循环。",
   "format": "break",
   "example": "for i in 0..5:\n    if i == 2:\n        break\n    print(i)",
   "explain": "i 为 0、1 时打印；i 到 2 时 break 直接跳出整个 for，所以只输出 0、1，不会打印 2。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "continue",
   "kind": "关键字",
   "meaning": "跳过本轮剩下的语句，进入下一轮。",
   "format": "continue",
   "example": "for i in 0..4:\n    if i == 2:\n        continue\n    print(i)",
   "explain": "i 为 2 时 continue 跳过 print，直接下一轮；输出 0、1、3。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "def",
   "kind": "关键字",
   "meaning": "定义一个函数。",
   "format": "def 名字(参数):\n    语句",
   "example": "def add(a, b):\n    return a + b\nprint(add(1, 2))",
   "explain": "定义 add，接收 a、b；`return a + b` 返回 3；print 输出 3。func、fn 是 def 的别名。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "return",
   "kind": "关键字",
   "meaning": "从函数返回一个值并结束函数。",
   "format": "return 值",
   "example": "def f(x):\n    return x * 2\nprint(f(3))",
   "explain": "f(3) 返回 6；print 输出 6。return 后面的语句不会再执行。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "true",
   "kind": "关键字",
   "meaning": "布尔真值。",
   "format": "true",
   "example": "var ok = true\nif ok:\n    print(\"yes\")",
   "explain": "ok 为真，if 条件成立，输出 yes。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "false",
   "kind": "关键字",
   "meaning": "布尔假值。",
   "format": "false",
   "example": "var ok = false\nif ok:\n    print(\"yes\")\nelse:\n    print(\"no\")",
   "explain": "ok 为假，if 不成立，走 else，输出 no。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "and",
   "kind": "关键字",
   "meaning": "逻辑与 / 逻辑或 / 逻辑非。",
   "format": "a and b  /  a or b  /  not a",
   "example": "var a = true\nvar b = false\nprint(a and b)\nprint(a or b)\nprint(not a)",
   "explain": "a and b 只有两边都真才真，输出 false；a or b 只要一边真就真，输出 true；not a 取反，输出 false。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "or",
   "kind": "关键字",
   "meaning": "逻辑与 / 逻辑或 / 逻辑非。",
   "format": "a and b  /  a or b  /  not a",
   "example": "var a = true\nvar b = false\nprint(a and b)\nprint(a or b)\nprint(not a)",
   "explain": "a and b 只有两边都真才真，输出 false；a or b 只要一边真就真，输出 true；not a 取反，输出 false。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "not",
   "kind": "关键字",
   "meaning": "逻辑与 / 逻辑或 / 逻辑非。",
   "format": "a and b  /  a or b  /  not a",
   "example": "var a = true\nvar b = false\nprint(a and b)\nprint(a or b)\nprint(not a)",
   "explain": "a and b 只有两边都真才真，输出 false；a or b 只要一边真就真，输出 true；not a 取反，输出 false。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "import",
   "kind": "关键字",
   "meaning": "导入一个模块，用 模块名.符号 访问。",
   "format": "import 模块名",
   "example": "import mathx\nprint(mathx.sqrt(9))",
   "explain": "导入 mathx 后，用 mathx.sqrt(9) 调用模块里的函数，输出 3。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "as",
   "kind": "关键字",
   "meaning": "导入时给模块起别名。",
   "format": "import 模块名 as 别名",
   "example": "import mathx as m\nprint(m.sqrt(16))",
   "explain": "把 mathx 命名为 m；m.sqrt(16) 输出 4。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "from",
   "kind": "关键字",
   "meaning": "从模块里只导入指定符号。",
   "format": "from 模块名 import 符号",
   "example": "from mathx import sqrt\nprint(sqrt(25))",
   "explain": "只导入 sqrt，调用时不用写模块名前缀；sqrt(25) 输出 5。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "export",
   "kind": "关键字",
   "meaning": "把当前文件已有的函数/变量名字导出给其他文件（export 只写名字，不重新声明）。",
   "format": "export 名字  /  export 名字1, 名字2",
   "example": "def hello()\n    return \"hi\"\nexport hello\nprint(hello())",
   "explain": "先定义 hello，再用 `export hello` 标记导出；本文件内直接调用输出 hi，其他文件 import 后也能用。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "use",
   "kind": "关键字",
   "meaning": "把模块的全部导出符号直接注入当前作用域。",
   "format": "use 模块名",
   "example": "use mathx\nprint(sqrt(36))",
   "explain": "use 相当于星号导入；sqrt 可以直接写，不必加 mathx. 前缀。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "try",
   "kind": "关键字",
   "meaning": "捕获可能出错的代码块。",
   "format": "try:\n    语句\ncatch 异常名:\n    处理",
   "example": "try:\n    raise MyErr(\"坏了\")\ncatch MyErr:\n    print(\"捕获\")",
   "explain": "try 里主动 raise MyErr；catch MyErr 接住，输出 `捕获`。没有 catch 的错误会中断程序。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "catch",
   "kind": "关键字",
   "meaning": "接住 try 里抛出的指定异常。",
   "format": "catch 异常名:",
   "example": "try:\n    var x = 1 / 0\ncatch ZeroDivisionError:\n    print(\"除零\")",
   "explain": "1 / 0 抛出 ZeroDivisionError；catch 接住后输出 `除零`，程序继续运行。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "finally",
   "kind": "关键字",
   "meaning": "无论是否出错都执行的收尾块；必须跟在 try/catch 后面。",
   "format": "try:\n    语句\ncatch 异常名:\n    处理\nfinally:\n    语句",
   "example": "exception E\ntry:\n    print(\"try\")\ncatch E:\n    print(\"catch\")\nfinally:\n    print(\"done\")",
   "explain": "try 打印 try；没有异常就不进 catch；无论有没有异常，finally 都会打印 done。finally 不能单独使用。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "raise",
   "kind": "关键字",
   "meaning": "主动抛出一个异常。",
   "format": "raise 异常名(\"消息\")",
   "example": "exception MyErr\nraise MyErr(\"出错了\")",
   "explain": "`exception MyErr` 先定义异常类型；raise MyErr(\"出错了\") 抛出它，未被 catch 时程序报错并显示消息。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "exception",
   "kind": "关键字",
   "meaning": "定义一个自定义异常类型。",
   "format": "exception 异常名",
   "example": "exception MyErr\ntry:\n    raise MyErr(\"x\")\ncatch MyErr:\n    print(\"ok\")",
   "explain": "exception MyErr 创建异常类型；raise 抛它，catch MyErr 接住，输出 ok。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "global",
   "kind": "关键字",
   "meaning": "在函数内声明要修改全局变量；必须配合 set 使用。",
   "format": "global set 名字 = 新值",
   "example": "var total = 0\ndef add(n)\n    global set total = total + n\nadd(3)\nprint(total)",
   "explain": "total 在函数外；函数内 `global set total = ...` 声明要改全局变量，add(3) 后 total 变成 3。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "nonlocal",
   "kind": "关键字",
   "meaning": "在嵌套函数内声明要修改外层函数的局部变量；必须配合 set 使用。",
   "format": "nonlocal set 名字 = 新值",
   "example": "def outer()\n    var n = 1\n    def inner()\n        nonlocal set n = n + 1\n    inner()\n    return n\nprint(outer())",
   "explain": "n 是 outer 的局部变量；inner 里 nonlocal set n = n + 1 改的是外层那个 n，outer 返回 2。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "class",
   "kind": "关键字",
   "meaning": "定义一个类。",
   "format": "class 类名(父类):\n    语句",
   "example": "class Dog\n    def bark()\n        print(\"汪\")\nvar d = new Dog()\nd.bark()",
   "explain": "class Dog 定义类；new Dog() 创建实例 d；d.bark() 调用方法，输出 汪。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "new",
   "kind": "关键字",
   "meaning": "创建类的实例。",
   "format": "new 类名(参数)",
   "example": "class Point\n    var x = 0\nvar p = new Point()\nprint(p.x)",
   "explain": "new Point() 创建实例 p；p.x 是字段，初始 0，输出 0。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "super",
   "kind": "关键字",
   "meaning": "在子类里取得父类实例，用来调用父类方法。",
   "format": "var 父 = super()\n父.方法()",
   "example": "class A\n    def hi()\n        print(\"A\")\nclass B(A)\n    def hi()\n        var p = super()\n        p.hi()\n        print(\"B\")\nvar b = new B()\nb.hi()",
   "explain": "B 继承 A；B.hi 里 super() 取得父类实例 p，p.hi() 打印 A，再打印 B。不能直接写 super().hi()，当前版本会解析失败。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "cls",
   "kind": "关键字",
   "meaning": "清屏（清空终端/输出窗口），不是类引用。",
   "format": "cls",
   "example": "print(\"第一行\")\ncls\nprint(\"清屏后\")",
   "explain": "cls 清空终端画面，再打印清屏后。它和 Python 的 cls 类参数无关。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "exit",
   "kind": "关键字",
   "meaning": "立即结束脚本。",
   "format": "exit",
   "example": "print(\"开始\")\nexit\nprint(\"不会执行\")",
   "explain": "print 开始后 exit 结束程序，后面的 print 不会执行。（它同时是内建函数：exit() 也是合法调用形式。）",
   "status": "active",
   "extra_kinds": [
    "内建函数"
   ],
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "assert",
   "kind": "关键字",
   "meaning": "断言条件为真；为假时抛断言错误。",
   "format": "assert 条件",
   "example": "var x = 2\nassert x == 2\nprint(\"通过\")",
   "explain": "x == 2 为真，assert 通过，继续打印 通过；若 x 不是 2，会抛 AssertionError 并中断。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "switch",
   "kind": "关键字",
   "meaning": "按值/模式分支，类似 C 的 switch。",
   "format": "switch 值:\n    case 模式:\n        语句\n    default:\n        语句",
   "example": "var n = 2\nswitch n:\n    case 1:\n        print(\"一\")\n    case 2:\n        print(\"二\")\n    default:\n        print(\"其他\")",
   "explain": "n 为 2；case 1 不匹配，case 2 匹配，输出 二；default 是兜底。match 是 switch 的别名。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "case",
   "kind": "关键字",
   "meaning": "模式匹配里的一个分支。",
   "format": "case 模式:",
   "example": "var n = 1\nswitch n:\n    case 1:\n        print(\"one\")",
   "explain": "case 1 只在 n 等于 1 时执行；这里输出 one。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "default",
   "kind": "关键字",
   "meaning": "模式匹配的兜底分支。",
   "format": "default:",
   "example": "var n = 9\nswitch n:\n    case 1:\n        print(\"一\")\n    default:\n        print(\"其他\")",
   "explain": "n 为 9，没有 case 匹配，走 default，输出 其他。default 必须放在最后。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "nil",
   "kind": "关键字",
   "meaning": "表示空值/没有值。",
   "format": "nil",
   "example": "var x = nil\nif x == nil:\n    print(\"空\")",
   "explain": "x 被赋为空值；x == nil 成立，输出 空。nil、null、none 是同一个空值的三种写法。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "null",
   "kind": "关键字",
   "meaning": "表示空值/没有值。",
   "format": "nil",
   "example": "var x = nil\nif x == nil:\n    print(\"空\")",
   "explain": "x 被赋为空值；x == nil 成立，输出 空。nil、null、none 是同一个空值的三种写法。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "none",
   "kind": "关键字",
   "meaning": "表示空值/没有值。",
   "format": "nil",
   "example": "var x = nil\nif x == nil:\n    print(\"空\")",
   "explain": "x 被赋为空值；x == nil 成立，输出 空。nil、null、none 是同一个空值的三种写法。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "interface",
   "kind": "关键字",
   "meaning": "定义接口/抽象类容器，方法用 def 声明。",
   "format": "interface 名字:\n    def 方法()\n        return 0",
   "example": "interface Greet\n    def hello()\n        return 0\nclass A implements Greet\n    def hello()\n        print(\"hi\")\nvar a = new A()\na.hello()",
   "explain": "interface 声明方法形状；class A implements Greet 表示实现它，a.hello() 打印 hi。接口方法也要有缩进块。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "implements",
   "kind": "关键字",
   "meaning": "声明类实现某个接口。",
   "format": "class 类名 implements 接口名:",
   "example": "interface I\n    def f()\n        return 0\nclass C implements I\n    def f()\n        print(\"ok\")\nvar c = new C()\nc.f()",
   "explain": "C 声明实现 I；实现后可以像普通类一样创建 c 并调用 c.f()，输出 ok。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "namespace",
   "kind": "关键字",
   "meaning": "定义命名空间/容器类（当前实现为类容器）。",
   "format": "namespace 名字:\n    语句",
   "example": "namespace Util\n    def twice(x)\n        return x * 2\nprint(Util.twice(3))",
   "explain": "namespace Util 把 twice 收在 Util 下；Util.twice(3) 返回 6。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "sealed",
   "kind": "关键字",
   "meaning": "修饰类，表示密封类（当前主要作为标记保留）。",
   "format": "sealed class 类名:",
   "example": "sealed class FinalBox\n    var n = 1\nvar f = new FinalBox()\nprint(f.n)",
   "explain": "sealed 写在 class 前；FinalBox 正常可用，sealed 表示设计上不再扩展。当前版本以标记为主。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "abstract",
   "kind": "关键字",
   "meaning": "修饰类/方法，表示抽象。",
   "format": "abstract class 类名:",
   "example": "abstract class Base\n    def f()\n        print(\"base\")\nvar b = new Base()\nb.f()",
   "explain": "abstract 标记 Base 为抽象类；当前版本仍可实例化，主要用于设计标记。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "override",
   "kind": "关键字",
   "meaning": "修饰方法，表示覆盖父类方法。",
   "format": "override def 方法():",
   "example": "class A\n    def f()\n        print(\"A\")\nclass B(A)\n    override def f()\n        print(\"B\")\nvar b = new B()\nb.f()",
   "explain": "B 覆盖 A 的 f；b.f() 调用 B 的版本，输出 B。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "public",
   "kind": "关键字",
   "meaning": "成员可见性修饰符。",
   "format": "public def 方法():",
   "example": "class C\n    private var secret = 1\n    public def get()\n        return this.secret\nvar c = new C()\nprint(c.get())",
   "explain": "secret 标记 private，get 标记 public；类内部 get 仍能读 secret，返回 1。当前可见性主要作为设计标记。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "private",
   "kind": "关键字",
   "meaning": "成员可见性修饰符。",
   "format": "public def 方法():",
   "example": "class C\n    private var secret = 1\n    public def get()\n        return this.secret\nvar c = new C()\nprint(c.get())",
   "explain": "secret 标记 private，get 标记 public；类内部 get 仍能读 secret，返回 1。当前可见性主要作为设计标记。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "protected",
   "kind": "关键字",
   "meaning": "成员可见性修饰符。",
   "format": "public def 方法():",
   "example": "class C\n    private var secret = 1\n    public def get()\n        return this.secret\nvar c = new C()\nprint(c.get())",
   "explain": "secret 标记 private，get 标记 public；类内部 get 仍能读 secret，返回 1。当前可见性主要作为设计标记。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "with",
   "kind": "关键字",
   "meaning": "预留：资源自动管理/上下文块（当前未实现）。",
   "format": "（当前无可用语法）",
   "example": "# 当前版本写 with 会触发“关键字已保留”语法错误",
   "explain": "它已经被 lexer 保留，避免未来特性与普通变量名冲突；现阶段不要使用。",
   "status": "reserved",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "yield",
   "kind": "关键字",
   "meaning": "预留：生成器产出（当前未实现）。",
   "format": "（当前无可用语法）",
   "example": "# 当前版本写 yield 会触发“关键字已保留”语法错误",
   "explain": "它已经被 lexer 保留，避免未来特性与普通变量名冲突；现阶段不要使用。",
   "status": "reserved",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "print",
   "kind": "内建函数",
   "meaning": "打印：把括号里的内容输出到屏幕，末尾换行。",
   "format": "print(\"xxx\")  /  print(变量)",
   "example": "var a = 1\nprint(\"1\")\nprint(a)\nprint(\"a\")",
   "explain": "`print(\"1\")` 括号里是字符串 1，输出 1；`print(a)` 括号里是变量 a，输出 a 保存的值 1；`print(\"a\")` 括号里是字符串 a，输出 a。引号只表示字符串，不会把引号一起输出。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "input",
   "kind": "内建函数",
   "meaning": "读取一行输入并尝试转成数值。",
   "format": "input(提示)",
   "example": "var n = input(\"数字：\")\nprint(n + 1)",
   "explain": "提示后读取一行；输入 4 会转成数值 4，print(n + 1) 输出 5。无法转成数值会报错。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "inputstr",
   "kind": "内建函数",
   "meaning": "读取一行输入，保持字符串。",
   "format": "inputstr(提示)",
   "example": "var s = inputstr(\"名字：\")\nprint(\"你好\", s)",
   "explain": "输入的内容不会转数值；输入 Impor 后输出 你好 Impor。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "len",
   "kind": "内建函数",
   "meaning": "返回字符串长度或数组元素个数。",
   "format": "len(值)",
   "example": "print(len(\"abc\"))\nprint(len([1, 2, 3]))",
   "explain": "字符串 abc 长度 3，输出 3；数组 3 个元素，输出 3。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "range",
   "kind": "内建函数",
   "meaning": "生成整数序列，配合 for。",
   "format": "range(起点, 终点[, 步长])",
   "example": "for i in range(0, 3):\n    print(i)",
   "explain": "i 依次取 0、1、2（不包含终点 3），输出 0、1、2。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "type",
   "kind": "内建函数",
   "meaning": "返回值的类型名。",
   "format": "type(值)",
   "example": "print(type(1))\nprint(type(\"a\"))",
   "explain": "1 是整数，输出 int；\"a\" 是字符串，输出 str。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "type_of",
   "kind": "内建函数",
   "meaning": "返回值的类型名。",
   "format": "type(值)",
   "example": "print(type(1))\nprint(type(\"a\"))",
   "explain": "1 是整数，输出 int；\"a\" 是字符串，输出 str。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "to_num",
   "kind": "内建函数",
   "meaning": "把值转成数值/整数。",
   "format": "int(值)",
   "example": "print(int(\"12\") + 1)",
   "explain": "字符串 12 转成整数 12，再加 1，输出 13。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "int",
   "kind": "内建函数",
   "meaning": "把值转成数值/整数。",
   "format": "int(值)",
   "example": "print(int(\"12\") + 1)",
   "explain": "字符串 12 转成整数 12，再加 1，输出 13。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "to_str",
   "kind": "内建函数",
   "meaning": "把值转成字符串。",
   "format": "str(值)",
   "example": "print(str(12) + \"!\")",
   "explain": "12 转成字符串 12，再拼接 !，输出 12!。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "str",
   "kind": "内建函数",
   "meaning": "把值转成字符串。",
   "format": "str(值)",
   "example": "print(str(12) + \"!\")",
   "explain": "12 转成字符串 12，再拼接 !，输出 12!。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "abs",
   "kind": "内建函数",
   "meaning": "返回绝对值。",
   "format": "abs(数值)",
   "example": "print(abs(-3))",
   "explain": "绝对值把 -3 变成 3，输出 3。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "min",
   "kind": "内建函数",
   "meaning": "取最小值 / 最大值。",
   "format": "min(a, b, ...)",
   "example": "print(min(2, 5))\nprint(max(2, 5))",
   "explain": "min 输出 2，max 输出 5。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "max",
   "kind": "内建函数",
   "meaning": "取最小值 / 最大值。",
   "format": "min(a, b, ...)",
   "example": "print(min(2, 5))\nprint(max(2, 5))",
   "explain": "min 输出 2，max 输出 5。",
   "status": "active",
   "category": "host",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "clamp",
   "kind": "内建函数",
   "meaning": "把数值限制在区间内。",
   "format": "clamp(x, 下界, 上界)",
   "example": "print(clamp(10, 0, 5))",
   "explain": "10 超过上界 5，被限制为 5，输出 5。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "trim",
   "kind": "内建函数",
   "meaning": "去首尾空白 / 转大写 / 转小写。",
   "format": "upper(字符串)",
   "example": "print(upper(\"abc\"))\nprint(trim(\"  hi  \"))",
   "explain": "upper 输出 ABC；trim 去掉两边空格，输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "upper",
   "kind": "内建函数",
   "meaning": "去首尾空白 / 转大写 / 转小写。",
   "format": "upper(字符串)",
   "example": "print(upper(\"abc\"))\nprint(trim(\"  hi  \"))",
   "explain": "upper 输出 ABC；trim 去掉两边空格，输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "lower",
   "kind": "内建函数",
   "meaning": "去首尾空白 / 转大写 / 转小写。",
   "format": "upper(字符串)",
   "example": "print(upper(\"abc\"))\nprint(trim(\"  hi  \"))",
   "explain": "upper 输出 ABC；trim 去掉两边空格，输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "strjoin",
   "kind": "内建函数",
   "meaning": "把数组拼成一个字符串。",
   "format": "strjoin(数组[, 分隔符])",
   "example": "print(strjoin([\"a\", \"b\"], \"-\"))",
   "explain": "用 - 连接 a、b，输出 a-b。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "randi",
   "kind": "内建函数",
   "meaning": "随机整数 / 随机字符串。",
   "format": "randi(a, b)",
   "example": "print(randi(1, 3))",
   "explain": "在 1 到 3 之间随机取一个整数；每次运行结果可能不同。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "randstr",
   "kind": "内建函数",
   "meaning": "随机整数 / 随机字符串。",
   "format": "randi(a, b)",
   "example": "print(randi(1, 3))",
   "explain": "在 1 到 3 之间随机取一个整数；每次运行结果可能不同。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "now",
   "kind": "内建函数",
   "meaning": "当前时间 / CPU 时间 / 暂停。",
   "format": "sleep(秒)",
   "example": "print(\"start\")\nsleep(1)\nprint(\"end\")",
   "explain": "先输出 start，暂停 1 秒，再输出 end。wait 是 sleep 的别名。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "clock",
   "kind": "内建函数",
   "meaning": "当前时间 / CPU 时间 / 暂停。",
   "format": "sleep(秒)",
   "example": "print(\"start\")\nsleep(1)\nprint(\"end\")",
   "explain": "先输出 start，暂停 1 秒，再输出 end。wait 是 sleep 的别名。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "sleep",
   "kind": "内建函数",
   "meaning": "当前时间 / CPU 时间 / 暂停。",
   "format": "sleep(秒)",
   "example": "print(\"start\")\nsleep(1)\nprint(\"end\")",
   "explain": "先输出 start，暂停 1 秒，再输出 end。wait 是 sleep 的别名。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "wait",
   "kind": "内建函数",
   "meaning": "当前时间 / CPU 时间 / 暂停。",
   "format": "sleep(秒)",
   "example": "print(\"start\")\nsleep(1)\nprint(\"end\")",
   "explain": "先输出 start，暂停 1 秒，再输出 end。wait 是 sleep 的别名。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "fileread",
   "kind": "内建函数",
   "meaning": "读文件 / 覆盖写文件 / 判断文件是否存在。",
   "format": "filewrite(\"a.txt\", \"hi\")",
   "example": "filewrite(\"a.txt\", \"hi\")\nprint(fileread(\"a.txt\"))",
   "explain": "filewrite 写入 hi；fileread 读回来，print 输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "filewrite",
   "kind": "内建函数",
   "meaning": "读文件 / 覆盖写文件 / 判断文件是否存在。",
   "format": "filewrite(\"a.txt\", \"hi\")",
   "example": "filewrite(\"a.txt\", \"hi\")\nprint(fileread(\"a.txt\"))",
   "explain": "filewrite 写入 hi；fileread 读回来，print 输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "fileexists",
   "kind": "内建函数",
   "meaning": "读文件 / 覆盖写文件 / 判断文件是否存在。",
   "format": "filewrite(\"a.txt\", \"hi\")",
   "example": "filewrite(\"a.txt\", \"hi\")\nprint(fileread(\"a.txt\"))",
   "explain": "filewrite 写入 hi；fileread 读回来，print 输出 hi。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "json_encode",
   "kind": "内建函数",
   "meaning": "JSON 序列化 / 解析。",
   "format": "json_encode(值)",
   "example": "var s = json_encode({\"a\": 1})\nprint(s)\nprint(json_decode(s)[\"a\"])",
   "explain": "json_encode 把字典变成 JSON 字符串；json_decode 再解析回来，[\"a\"] 取值 1。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "json_decode",
   "kind": "内建函数",
   "meaning": "JSON 序列化 / 解析。",
   "format": "json_encode(值)",
   "example": "var s = json_encode({\"a\": 1})\nprint(s)\nprint(json_decode(s)[\"a\"])",
   "explain": "json_encode 把字典变成 JSON 字符串；json_decode 再解析回来，[\"a\"] 取值 1。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "regex_match",
   "kind": "内建函数",
   "meaning": "正则整串匹配 / 查找 / 替换。",
   "format": "regex_match(文本, 模式)",
   "example": "print(regex_match(\"abc\", \"a.*\"))",
   "explain": "模式 a.* 匹配整串 abc，返回 true。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "regex_find",
   "kind": "内建函数",
   "meaning": "正则整串匹配 / 查找 / 替换。",
   "format": "regex_match(文本, 模式)",
   "example": "print(regex_match(\"abc\", \"a.*\"))",
   "explain": "模式 a.* 匹配整串 abc，返回 true。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "regex_replace",
   "kind": "内建函数",
   "meaning": "正则整串匹配 / 查找 / 替换。",
   "format": "regex_match(文本, 模式)",
   "example": "print(regex_match(\"abc\", \"a.*\"))",
   "explain": "模式 a.* 匹配整串 abc，返回 true。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "mem",
   "kind": "内建函数",
   "meaning": "查看自动内存 / 触发回收 / 取内存统计。",
   "format": "gc()",
   "example": "print(memstats())\nprint(gc())",
   "explain": "memstats 返回内存统计字典；gc 手动触发一次回收并返回清理对象数。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "gc",
   "kind": "内建函数",
   "meaning": "查看自动内存 / 触发回收 / 取内存统计。",
   "format": "gc()",
   "example": "print(memstats())\nprint(gc())",
   "explain": "memstats 返回内存统计字典；gc 手动触发一次回收并返回清理对象数。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "memstats",
   "kind": "内建函数",
   "meaning": "查看自动内存 / 触发回收 / 取内存统计。",
   "format": "gc()",
   "example": "print(memstats())\nprint(gc())",
   "explain": "memstats 返回内存统计字典；gc 手动触发一次回收并返回清理对象数。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_open",
   "kind": "内建函数",
   "meaning": "受控调用原生库函数。",
   "format": "ffi_open(\"库路径\")",
   "example": "var lib = ffi_open(\"C:\\\\Windows\\\\System32\\\\msvcrt.dll\")\nprint(ffi_call(lib, \"strlen\", [\"abc\"], \"int\", [\"cstr\"]))",
   "explain": "先打开允许清单内的库；strlen 用 cstr 参数接收字符串，返回长度 3。需要先配置 FFI 允许清单。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_call",
   "kind": "内建函数",
   "meaning": "受控调用原生库函数。",
   "format": "ffi_open(\"库路径\")",
   "example": "var lib = ffi_open(\"C:\\\\Windows\\\\System32\\\\msvcrt.dll\")\nprint(ffi_call(lib, \"strlen\", [\"abc\"], \"int\", [\"cstr\"]))",
   "explain": "先打开允许清单内的库；strlen 用 cstr 参数接收字符串，返回长度 3。需要先配置 FFI 允许清单。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_alloc",
   "kind": "内建函数",
   "meaning": "受控原生缓冲区读写。",
   "format": "ffi_alloc(字节数)",
   "example": "var b = ffi_alloc(8)\nffi_write_i64(b, 42)\nprint(ffi_read_i64(b))",
   "explain": "分配 8 字节缓冲区 b；写入整数 42；再读出来，输出 42。token 由运行时托管，不需要手动 free。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_alloc_str",
   "kind": "内建函数",
   "meaning": "受控原生缓冲区读写。",
   "format": "ffi_alloc(字节数)",
   "example": "var b = ffi_alloc(8)\nffi_write_i64(b, 42)\nprint(ffi_read_i64(b))",
   "explain": "分配 8 字节缓冲区 b；写入整数 42；再读出来，输出 42。token 由运行时托管，不需要手动 free。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_read_i64",
   "kind": "内建函数",
   "meaning": "受控原生缓冲区读写。",
   "format": "ffi_alloc(字节数)",
   "example": "var b = ffi_alloc(8)\nffi_write_i64(b, 42)\nprint(ffi_read_i64(b))",
   "explain": "分配 8 字节缓冲区 b；写入整数 42；再读出来，输出 42。token 由运行时托管，不需要手动 free。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_write_i64",
   "kind": "内建函数",
   "meaning": "受控原生缓冲区读写。",
   "format": "ffi_alloc(字节数)",
   "example": "var b = ffi_alloc(8)\nffi_write_i64(b, 42)\nprint(ffi_read_i64(b))",
   "explain": "分配 8 字节缓冲区 b；写入整数 42；再读出来，输出 42。token 由运行时托管，不需要手动 free。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "ffi_read_str",
   "kind": "内建函数",
   "meaning": "受控原生缓冲区读写。",
   "format": "ffi_alloc(字节数)",
   "example": "var b = ffi_alloc(8)\nffi_write_i64(b, 42)\nprint(ffi_read_i64(b))",
   "explain": "分配 8 字节缓冲区 b；写入整数 42；再读出来，输出 42。token 由运行时托管，不需要手动 free。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "|>",
   "kind": "运算符",
   "meaning": "管道运算符：把左侧的值作为右侧调用的第一个参数，专为链式数据流写法设计。",
   "format": "值 |> 函数(其余参数)",
   "example": "def add(a, b)\n    return a + b\nprint(3 |> add(4))",
   "explain": "`3 |> add(4)` 等价于 `add(3, 4)`，所以输出 7。管道在解释器与完整 C 后端一致（v3.7.8 起是普通调用）；自举编译器 imporc 的子集不含管道，遇到会明确报错，不会静默改语义。",
   "status": "active",
   "category": "",
   "stub": false,
   "doc_source": "impor/syntax_ref.py"
  },
  {
   "name": "all",
   "kind": "内建函数",
   "meaning": "全部元素为真返回 true。",
   "format": "all(arr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "angle",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(angle)` 为准。分类见下方后端归属。",
   "format": "angle(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "any",
   "kind": "内建函数",
   "meaning": "任一元素为真返回 true。",
   "format": "any(arr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "args",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(args)` 为准。分类见下方后端归属。",
   "format": "args(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrappend",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrappend)` 为准。分类见下方后端归属。",
   "format": "arrappend(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrcount",
   "kind": "内建函数",
   "meaning": "等于 v 的元素个数。",
   "format": "arrcount(arr, v)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "arrdup",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrdup)` 为准。分类见下方后端归属。",
   "format": "arrdup(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrfill",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrfill)` 为准。分类见下方后端归属。",
   "format": "arrfill(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrfind",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrfind)` 为准。分类见下方后端归属。",
   "format": "arrfind(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrinsert",
   "kind": "内建函数",
   "meaning": "在位置 i 插入，返回新数组。",
   "format": "arrinsert(arr, i, v)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "arrpop",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrpop)` 为准。分类见下方后端归属。",
   "format": "arrpop(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrremove",
   "kind": "内建函数",
   "meaning": "删除首个等于 v 的元素，返回新数组；不存在报错。",
   "format": "arrremove(arr, v)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "arrrev",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(arrrev)` 为准。分类见下方后端归属。",
   "format": "arrrev(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "arrsort",
   "kind": "内建函数",
   "meaning": "排序后的新数组，不改原数组。",
   "format": "arrsort(arr[, reverse])",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "atomic_add",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_add)` 为准。分类见下方后端归属。",
   "format": "atomic_add(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_cas",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_cas)` 为准。分类见下方后端归属。",
   "format": "atomic_cas(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_exchange",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_exchange)` 为准。分类见下方后端归属。",
   "format": "atomic_exchange(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_load",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_load)` 为准。分类见下方后端归属。",
   "format": "atomic_load(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_new",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_new)` 为准。分类见下方后端归属。",
   "format": "atomic_new(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_store",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_store)` 为准。分类见下方后端归属。",
   "format": "atomic_store(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "atomic_sub",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(atomic_sub)` 为准。分类见下方后端归属。",
   "format": "atomic_sub(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "autogc",
   "kind": "内建函数",
   "meaning": "查询/设置自动回收阈值（0 关闭）。",
   "format": "autogc([limit])",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "breakpoint",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(breakpoint)` 为准。分类见下方后端归属。",
   "format": "breakpoint(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ceil",
   "kind": "内建函数",
   "meaning": "向上取整。",
   "format": "ceil(x)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "chr",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(chr)` 为准。分类见下方后端归属。",
   "format": "chr(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cond_new",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cond_new)` 为准。分类见下方后端归属。",
   "format": "cond_new(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cond_notify",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cond_notify)` 为准。分类见下方后端归属。",
   "format": "cond_notify(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cond_notify_all",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cond_notify_all)` 为准。分类见下方后端归属。",
   "format": "cond_notify_all(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cond_wait",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cond_wait)` 为准。分类见下方后端归属。",
   "format": "cond_wait(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cond_wait_ms",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cond_wait_ms)` 为准。分类见下方后端归属。",
   "format": "cond_wait_ms(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "cpu_count",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(cpu_count)` 为准。分类见下方后端归属。",
   "format": "cpu_count(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "distance",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(distance)` 为准。分类见下方后端归属。",
   "format": "distance(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "div",
   "kind": "内建函数",
   "meaning": "整数除法，向下取整（对齐 C 后端 rt_div；除零报错，v2.16）。",
   "format": "div(a, b)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "enumerate",
   "kind": "内建函数",
   "meaning": "每项变成 [下标, 值]。",
   "format": "enumerate(arr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "exedir",
   "kind": "内建函数",
   "meaning": "当前程序所在目录；供自举编译器定位随包运行时。",
   "format": "exedir()",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "expect",
   "kind": "内建函数",
   "meaning": "v4.2：表驱动断言。失败时给出期望/实际值，便于定位哪一行用例。",
   "format": "v4.2",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "ffi_buffer_size",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ffi_buffer_size)` 为准。分类见下方后端归属。",
   "format": "ffi_buffer_size(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ffi_buffers",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ffi_buffers)` 为准。分类见下方后端归属。",
   "format": "ffi_buffers(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ffi_read_f64",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ffi_read_f64)` 为准。分类见下方后端归属。",
   "format": "ffi_read_f64(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ffi_read_str_at",
   "kind": "内建函数",
   "meaning": "读取原生侧返回的 char* 地址（v3.10）。",
   "format": "ffi_read_str_at(addr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "ffi_write_f64",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ffi_write_f64)` 为准。分类见下方后端归属。",
   "format": "ffi_write_f64(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ffi_write_str",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ffi_write_str)` 为准。分类见下方后端归属。",
   "format": "ffi_write_str(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "filecat",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(filecat)` 为准。分类见下方后端归属。",
   "format": "filecat(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "filelines",
   "kind": "内建函数",
   "meaning": "读文件并按行切分；读完不保留整块文本。",
   "format": "filelines(path)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "filelist",
   "kind": "内建函数",
   "meaning": "返回目录下的文件名数组（不含 . 和 ..）。",
   "format": "filelist(dir)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "filemkdir",
   "kind": "内建函数",
   "meaning": "创建目录，已存在则忽略。",
   "format": "filemkdir(dir)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "filemv",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(filemv)` 为准。分类见下方后端归属。",
   "format": "filemv(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "filesize",
   "kind": "内建函数",
   "meaning": "返回文件字节数；目录返回 0。",
   "format": "filesize(path)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "filewritebytes",
   "kind": "内建函数",
   "meaning": "把 0-255 的整数序列按字节写入文件。",
   "format": "filewritebytes(path, 表)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "filter",
   "kind": "内建函数",
   "meaning": "保留 fn(x) 为真的元素。",
   "format": "filter(fn, arr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "floor",
   "kind": "内建函数",
   "meaning": "向下取整。",
   "format": "floor(x)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "fps",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(fps)` 为准。分类见下方后端归属。",
   "format": "fps(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "frame",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(frame)` 为准。分类见下方后端归属。",
   "format": "frame(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "hash",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(hash)` 为准。分类见下方后端归属。",
   "format": "hash(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "import_path",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(import_path)` 为准。分类见下方后端归属。",
   "format": "import_path(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "lerp",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(lerp)` 为准。分类见下方后端归属。",
   "format": "lerp(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "list",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(list)` 为准。分类见下方后端归属。",
   "format": "list(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "host",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "map",
   "kind": "内建函数",
   "meaning": "对每个元素调用 fn，收集结果。",
   "format": "map(fn, arr)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "max_arr",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(max_arr)` 为准。分类见下方后端归属。",
   "format": "max_arr(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "min_arr",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(min_arr)` 为准。分类见下方后端归属。",
   "format": "min_arr(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "mutex_lock",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(mutex_lock)` 为准。分类见下方后端归属。",
   "format": "mutex_lock(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "mutex_new",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(mutex_new)` 为准。分类见下方后端归属。",
   "format": "mutex_new(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "mutex_trylock",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(mutex_trylock)` 为准。分类见下方后端归属。",
   "format": "mutex_trylock(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "mutex_unlock",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(mutex_unlock)` 为准。分类见下方后端归属。",
   "format": "mutex_unlock(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "open",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(open)` 为准。分类见下方后端归属。",
   "format": "open(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "ord",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(ord)` 为准。分类见下方后端归属。",
   "format": "ord(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "pause",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(pause)` 为准。分类见下方后端归属。",
   "format": "pause(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "readln",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(readln)` 为准。分类见下方后端归属。",
   "format": "readln(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "reload",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(reload)` 为准。分类见下方后端归属。",
   "format": "reload(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "interpreter_only",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "remap",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(remap)` 为准。分类见下方后端归属。",
   "format": "remap(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "rgb",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(rgb)` 为准。分类见下方后端归属。",
   "format": "rgb(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "round",
   "kind": "内建函数",
   "meaning": "四舍六入五成双；不带 n 返回整数。",
   "format": "round(x[, n])",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "run_tasks",
   "kind": "内建函数",
   "meaning": "按顺序运行协程任务，返回结果数组。",
   "format": "run_tasks([t1, t2])",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "seed",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(seed)` 为准。分类见下方后端归属。",
   "format": "seed(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "shuffle",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(shuffle)` 为准。分类见下方后端归属。",
   "format": "shuffle(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "sign",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(sign)` 为准。分类见下方后端归属。",
   "format": "sign(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "snapshot",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(snapshot)` 为准。分类见下方后端归属。",
   "format": "snapshot(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "strcount",
   "kind": "内建函数",
   "meaning": "子串出现次数（不重叠）。",
   "format": "strcount(s, sub)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strcut",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(strcut)` 为准。分类见下方后端归属。",
   "format": "strcut(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "strend",
   "kind": "内建函数",
   "meaning": "是否以 suffix 结尾。",
   "format": "strend(s, suffix)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strfind",
   "kind": "内建函数",
   "meaning": "返回子串首次出现的字符下标，找不到返回 -1。",
   "format": "strfind(s, sub, start=0)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strlines",
   "kind": "内建函数",
   "meaning": "按",
   "format": "strlines(s)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strpad",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(strpad)` 为准。分类见下方后端归属。",
   "format": "strpad(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "strreplace",
   "kind": "内建函数",
   "meaning": "一次扫描替换全部子串，避免逐字符拼接。",
   "format": "strreplace(s, old, new)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strsplit",
   "kind": "内建函数",
   "meaning": "按分隔符切串；无分隔符按连续空白切。",
   "format": "strsplit(s[, sep[, maxsplit]])",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "strstart",
   "kind": "内建函数",
   "meaning": "是否以 prefix 开头。",
   "format": "strstart(s, prefix)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "sum_arr",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(sum_arr)` 为准。分类见下方后端归属。",
   "format": "sum_arr(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "system",
   "kind": "内建函数",
   "meaning": "执行外部命令，返回退出码（v2.14，自举工具链）。",
   "format": "system(cmd)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "task_status",
   "kind": "内建函数",
   "meaning": "返回 new/done。",
   "format": "task_status(t)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "interpreter_only",
   "stub": false,
   "doc_source": "impor/builtins.py"
  },
  {
   "name": "thread_alive",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(thread_alive)` 为准。分类见下方后端归属。",
   "format": "thread_alive(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "thread_id",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(thread_id)` 为准。分类见下方后端归属。",
   "format": "thread_id(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "thread_join",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(thread_join)` 为准。分类见下方后端归属。",
   "format": "thread_join(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "thread_spawn",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(thread_spawn)` 为准。分类见下方后端归属。",
   "format": "thread_spawn(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "vec2",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(vec2)` 为准。分类见下方后端归属。",
   "format": "vec2(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "watch",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(watch)` 为准。分类见下方后端归属。",
   "format": "watch(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "writeln",
   "kind": "内建函数",
   "meaning": "官方语法表（impor/syntax_ref.py）尚未为该内建补全说明；调用约定以 REPL 的 `help(writeln)` 为准。分类见下方后端归属。",
   "format": "writeln(...)",
   "example": "",
   "explain": "",
   "status": "active",
   "category": "runtime",
   "stub": true,
   "doc_source": ""
  },
  {
   "name": "zip",
   "kind": "内建函数",
   "meaning": "按位置组合，长度取最短。",
   "format": "zip(a, b, ...)",
   "example": "",
   "explain": "签名与说明取自 impor/builtins.py 的函数注释。",
   "status": "active",
   "category": "runtime",
   "stub": false,
   "doc_source": "impor/builtins.py"
  }
 ],
 "matrix": {
  "backends": [
   {
    "key": "interp",
    "label": "解释器"
   },
   {
    "key": "ctrans",
    "label": "转译器"
   },
   {
    "key": "cnative",
    "label": "C 后端(完整)"
   },
   {
    "key": "cauto",
    "label": "C 后端(默认auto)"
   },
   {
    "key": "imporc",
    "label": "imporc"
   },
   {
    "key": "nvm",
    "label": "NVM 自有字节码"
   }
  ],
  "rows": [
   {
    "feature": "类型化 catch（类型不匹配要外抛）",
    "case": "内联用例",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "64 位整数溢出（应报错而不是回绕）",
    "case": "内联用例",
    "backends": {
     "interp": {
      "state": "warn",
      "note": "出错但输出一致"
     },
     "ctrans": {
      "state": "warn",
      "note": "输出不同"
     },
     "cnative": {
      "state": "warn",
      "note": "出错但输出一致",
      "reason": "FAIL —— 文档： docs/errors.md#E1012"
     },
     "cauto": {
      "state": "warn",
      "note": "出错但输出一致"
     },
     "imporc": {
      "state": "warn",
      "note": "出错但输出一致",
      "reason": "FAIL —— 文档： docs/errors.md#E1012"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "标准库 import（import math）",
    "case": "内联用例",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— 解释器是唯一语义定义：先用 impor run C:\\Users\\41482\\AppData\\Local\\Temp\\mx_c15x5c4_\\inline.impor 验证逻辑；C"
     },
     "cauto": {
      "state": "fail",
      "note": "编译期拒绝"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3583: error: 'g_import' undeclared"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "基础算术 / 打印",
    "case": "变量、算术、print",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3608: error: 'g_assert' undeclared"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "字符串运算",
    "case": "字符串方法、拼接",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3587: error: 'g_strjoin' undeclared"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "数组与排序",
    "case": "数组、下标、循环",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— C:\\Users\\41482\\AppData\\Local\\Temp\\mx_1wkiwrg2\\case.impor : 第 5 行: 编译失败，不生成产物"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "字典统计",
    "case": "字典、键值遍历",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3588: error: 'g_sum_arr' undeclared"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "枚举",
    "case": "enum 定义与取值",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "函数与递归",
    "case": "函数、递归、循环",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— C:\\Users\\41482\\AppData\\Local\\Temp\\mx_yvkpkz1o\\case.impor : 第 9 行: 编译失败，不生成产物"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "闭包（一等函数）",
    "case": "嵌套函数、上值捕获",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "闭包示例（30）",
    "case": "闭包 + 高阶函数",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "类与方法",
    "case": "class、self、方法",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "继承 / super",
    "case": "继承、方法覆盖",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "异常（自定义 + catch）",
    "case": "exception、raise、try/catch/finally",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "异常边界用例",
    "case": "类型化 catch、越界、除零",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3640: error: identifier expected"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "JSON（标准库）",
    "case": "import json、序列化",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— out2.c:3587: error: 'g_json_encode' undeclared"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "泛型（v4.2）",
    "case": "def f<T> 声明位类型参数、调用点类型绑定",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "ok",
      "note": "一致"
     }
    }
   },
   {
    "feature": "线程 / 原子（v4.2）",
    "case": "thread_spawn/join、mutex、atomic_*",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "ok",
      "note": "一致"
     },
     "cauto": {
      "state": "ok",
      "note": "一致"
     },
     "imporc": {
      "state": "ok",
      "note": "一致"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "通道 / 线程池（v4.3）",
    "case": "std.channel 生产消费、std.pool 常驻 worker",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— 解释器是唯一语义定义：先用 impor run C:\\Users\\41482\\Desktop\\Impor_Master_Files\\ImporWorkAI\\Impor 5.2.0\\examples\\c"
     },
     "cauto": {
      "state": "fail",
      "note": "编译期拒绝"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— C:\\Users\\41482\\AppData\\Local\\Temp\\mx_exkikdj8\\case.impor : 第 174 行: 编译失败，不生成产物"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   },
   {
    "feature": "条件变量 / 阻塞通道（v4.3.1）",
    "case": "std.sync 挂起唤醒、有界通道阻塞、recv_timeout、跨行字面量与 nil",
    "backends": {
     "interp": {
      "state": "ok",
      "note": "一致"
     },
     "ctrans": {
      "state": "ok",
      "note": "一致"
     },
     "cnative": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— 解释器是唯一语义定义：先用 impor run C:\\Users\\41482\\Desktop\\Impor_Master_Files\\ImporWorkAI\\Impor 5.2.0\\examples\\c"
     },
     "cauto": {
      "state": "fail",
      "note": "编译期拒绝"
     },
     "imporc": {
      "state": "fail",
      "note": "编译期拒绝",
      "reason": "BUILD_FAIL —— C:\\Users\\41482\\AppData\\Local\\Temp\\mx_tobflqz8\\case.impor : 第 231 行: 编译失败，不生成产物"
     },
     "nvm": {
      "state": "fail",
      "note": "编译期拒绝"
     }
    }
   }
  ],
  "coverage": {
   "用例总数": {
    "passed": 20,
    "total": 20
   },
   "C 后端(完整)": {
    "passed": 16,
    "total": 20
   },
   "C 后端(auto)": {
    "passed": 16,
    "total": 20
   },
   "imporc": {
    "passed": 9,
    "total": 20
   },
   "NVM": {
    "passed": 10,
    "total": 20
   }
  },
  "violations": [
   "64 位整数溢出（应报错而不是回绕） × 转译器：输出与解释器不一致"
  ]
 },
 "caps": {
  "generated": "2026-11-26T20:10:32",
  "python": "3.13.18",
  "backends": [
   {
    "key": "interp",
    "label": "解释器"
   },
   {
    "key": "native",
    "label": "C 后端"
   },
   {
    "key": "wasm",
    "label": "WASM"
   },
   {
    "key": "vm",
    "label": "NVM 字节码"
   },
   {
    "key": "opt",
    "label": "OPTC"
   },
   {
    "key": "native64",
    "label": "Native64"
   }
  ],
  "cases": [
   {
    "file": "01_int.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1062 字节"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第5行: BackendError: 优化编译器后端暂不支持内建调用 range（第 5 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  4 │ var h = 0\n  5 │ for i in range(5)\n    │ ^^^^^^^^\n  6 │     h = h + i % 3\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第5行: BackendError: 原生后端暂不支持内建调用 range（第 5 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  4 │ var h = 0\n  5 │ for i in range(5)\n    │ ^^^^^^^^\n  6 │     h = h + i % 3\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "9223372036854775807",
     "4"
    ],
    "seconds": 2.26
   },
   {
    "file": "02_float.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "995 字节"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: BackendError: 原生后端本版暂不支持浮点（变量 a）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "3.75",
     "3.375"
    ],
    "seconds": 2.35
   },
   {
    "file": "03_str.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1039 字节"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: 优化编译器后端暂不支持内建调用 len（第 3 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var s = \"ab\" + \"cd\"\n  3 │ print(s, len(s))\n    │ ^^^^^^^^\n  4 │ print(\"x\" * 3)\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第3行: BackendError: 原生后端暂不支持内建调用 len（第 3 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var s = \"ab\" + \"cd\"\n  3 │ print(s, len(s))\n    │ ^^^^^^^^\n  4 │ print(\"x\" * 3)\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "abcd 4",
     "xxx"
    ],
    "seconds": 3.88
   },
   {
    "file": "04_list.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1031 字节"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: 优化编译器后端暂不支持内建调用 len（第 3 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var a = [1, 2, 3]\n  3 │ print(len(a), a[1] + a[2])\n    │ ^^^^^^^^\n  4 │ # EXPECT: 3 5\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第2行: BackendError: 原生后端暂不支持指令 LIST（__main__，第 2 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  1 │ // 列表：字面量 / 长度 / 下标读取\n  2 │ var a = [1, 2, 3]\n    │ ^^^^^^^^\n  3 │ print(len(a), a[1] + a[2])\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "3 5"
    ],
    "seconds": 4.34
   },
   {
    "file": "05_dict.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1057 字节"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: 优化编译器后端暂不支持内建调用 len（第 3 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var d = {\"k\": 7, \"j\": 2}\n  3 │ print(d[\"k\"], len(d))\n    │ ^^^^^^^^\n  4 │ # EXPECT: 7 2\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第2行: BackendError: 原生后端暂不支持指令 DICT（__main__，第 2 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  1 │ // 字典：字面量 / 键查 / 条目数\n  2 │ var d = {\"k\": 7, \"j\": 2}\n    │ ^^^^^^^^\n  3 │ print(d[\"k\"], len(d))\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "7 2"
    ],
    "seconds": 4.72
   },
   {
    "file": "06_class.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1023 字节"
     },
     "vm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第2行: BackendError: VM 后端暂不支持 class 定义（第 2 行）；请改用 `impor run` 执行 [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第7行: BackendError: 优化编译器后端暂不支持指令 NEW（__main__，第 7 行）；请改用 `impor run` 执行 [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  6 │         return self.x\n  7 │ var p = new P(7)\n    │ ^^^^^^^^\n  8 │ print(p.get())\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第7行: BackendError: 原生后端暂不支持指令 NEW（__main__，第 7 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  6 │         return self.x\n  7 │ var p = new P(7)\n    │ ^^^^^^^^\n  8 │ print(p.get())\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "7"
    ],
    "seconds": 5.04
   },
   {
    "file": "07_closure.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "无法生成语句：Def"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: 优化编译器后端暂不支持该语法（07_closure.impor:3:1: IR 暂不支持 嵌套 def（IR 只支持顶层函数；嵌套函数需要闭包表示））；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ def make(n)\n  3 │     def add(k)\n    │ ^^^^^^^^\n  4 │         nonlocal set n = n + k\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第3行: BackendError: 原生后端暂不支持该语法（07_closure.impor:3:1: IR 暂不支持 嵌套 def（IR 只支持顶层函数；嵌套函数需要闭包表示））；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ def make(n)\n  3 │     def add(k)\n    │ ^^^^^^^^\n  4 │         nonlocal set n = n + k\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "11 13"
    ],
    "seconds": 3.69
   },
   {
    "file": "08_generic.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "泛型函数 max2<T> 不在 WASM 后端内（需单态化，请用 C 后端）"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第6行: BackendError: 原生后端本版 print 仅支持 int/bool/str/none（第 6 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  5 │     return b\n  6 │ print(max2(9, 2), max2(\"a\", \"b\"))\n    │ ^^^^^^^^\n  7 │ # EXPECT: 9 b\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "9 b"
    ],
    "seconds": 3.94
   },
   {
    "file": "09_exception.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "无法生成语句：Raise"
     },
     "vm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第2行: BackendError: VM 后端暂不支持 exception 声明（第 2 行）；请改用 `impor run` 执行 [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第7行: BackendError: 优化编译器后端暂不支持指令 TRY_BEGIN（__main__，第 7 行）；请改用 `impor run` 执行 [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  6 │     return n\n  7 │ try\n    │ ^^^\n  8 │     print(check(1))\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第7行: BackendError: 原生后端暂不支持指令 TRY_BEGIN（__main__，第 7 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  6 │     return n\n  7 │ try\n    │ ^^^\n  8 │     print(check(1))\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "1",
     "caught neg"
    ],
    "seconds": 4.75
   },
   {
    "file": "10_builtin.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "调用目标不在 WASM 后端内：int"
     },
     "vm": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第2行: BackendError: 优化编译器后端暂不支持内建调用 int（第 2 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  1 │ // 内建：int() / str() 转换\n  2 │ var n = int(\"42\")\n    │ ^^^^^^^^\n  3 │ print(n + 1, str(42) + \"!\")\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第2行: BackendError: 原生后端暂不支持内建调用 int（第 2 行）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  1 │ // 内建：int() / str() 转换\n  2 │ var n = int(\"42\")\n    │ ^^^^^^^^\n  3 │ print(n + 1, str(42) + \"!\")\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "43 42!"
    ],
    "seconds": 3.59
   },
   {
    "file": "11_have.impor",
    "statuses": {
     "interp": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "native": {
      "raw": "ok",
      "state": "ok",
      "note": ""
     },
     "wasm": {
      "raw": "ok",
      "state": "ok",
      "note": "1291 字节"
     },
     "vm": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: VM 后端暂不支持 have 类型判定（第 3 行）；请改用 `impor run` 执行 [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  为什么： 操作数的类型不匹配；Impor 不做隐式类型转换。\n  修复： 用 str() / num() / int() / float() 显式转换后再运算，或修正其中一个操作数。\n  文档： docs/errors.md#E1099"
     },
     "opt": {
      "raw": "unsupported",
      "state": "fail",
      "note": "rc=1 impor: 运行错误: 第3行: BackendError: 优化编译器后端暂不支持该语法（11_have.impor:3:6: IR 暂不支持 TypeTest）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var a = 3\n  3 │ if a have int:\n    │ ^^^^^^^^\n  4 │     print(a)\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     },
     "native64": {
      "raw": "unsupported",
      "state": "fail",
      "note": "build rc=1 impor: 运行错误: 第3行: BackendError: 原生后端暂不支持该语法（11_have.impor:3:6: IR 暂不支持 TypeTest）；请改用 `impor run` [E1099]\n    （设 IMPOR_DEBUG=1 可查看完整调试栈）\n  2 │ var a = 3\n  3 │ if a have int:\n    │ ^^^^^^^^\n  4 │     print(a)\n  为什么： Impor 执行到这一步时遇到了未预期的情况。\n  修复： 检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。\n  文档： docs/errors.md#E1099"
     }
    },
    "expect": [
     "3",
     "False",
     "True",
     "True",
     "True",
     "True 7 True"
    ],
    "seconds": 5.36
   }
  ]
 }
};
