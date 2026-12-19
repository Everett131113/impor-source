/* ============================================================
   Impor 转换台 —— 逻辑层（v2）
   语法依据：impor 3.12.0 实机实测
   var / const / func / if-elif-else / while / for-in / range /
   print / 数组 / 字典 / 下标 / strcut / strreplace / strjoin /
   fileread / filewrite / fileexists / and / or / not / true / false / null
   ============================================================ */

const state = { src: "py", dst: "impor", base: null, lastWarn: [] };

const EXE_WHY = "生成 .exe 需要 C 编译器与链接器，浏览器里两者都没有，也没有落盘执行权限。";
const EXE_ALT = "在本地用 Impor 自带工具链：ImporPortable.exe build main.impor -o main.exe（内置 tcc，零依赖）。";

const ROUTES = {
  "py>impor": { ok: true },
  "c>impor": { ok: true },
  "impor>py": { ok: true },
  "impor>c": { ok: true },
  "py>exe": { ok: false, why: EXE_WHY, alt: EXE_ALT },
  "c>exe": { ok: false, why: EXE_WHY, alt: EXE_ALT },
  "impor>exe": { ok: false, why: EXE_WHY, alt: EXE_ALT },
  "exe>impor": {
    ok: false,
    why: ".exe 是机器码。还原可读源码需要反汇编、反编译与类型恢复，专业工具也只能做近似；浏览器里给不出可靠结果。",
    alt: "手上有源码就转源码；只剩 exe 时，请找原作者或原始仓库。"
  },
  "exe>py": { ok: false, why: ".exe 是机器码，无法还原为 Python。", alt: "请使用原始源码。" },
  "exe>c": { ok: false, why: ".exe 是机器码，无法还原为 C。", alt: "请使用原始源码。" }
};

const FORMAT_NAME = { py: "Python", c: "C", impor: "Impor", exe: ".exe" };
const SUFFIX = { py: "main.py", c: "main.c", impor: "main.impor", exe: "main.exe" };

/* ---------- 通用小工具 ---------- */
function splitArgs(s) {
  const args = [];
  let depth = 0, quote = null, buf = "";
  for (const ch of s) {
    if (quote) { buf += ch; if (ch === quote) quote = null; continue; }
    if (ch === '"' || ch === "'") { quote = ch; buf += ch; continue; }
    if ("([{".includes(ch)) depth++;
    else if (")]}".includes(ch)) depth--;
    if (ch === "," && depth === 0) { args.push(buf); buf = ""; continue; }
    buf += ch;
  }
  if (buf.trim()) args.push(buf);
  return args.map((a) => a.trim()).filter(Boolean);
}

const indentOf = (s) => {
  let n = 0;
  for (const ch of s) {
    if (ch === " ") n++;
    else if (ch === "\t") n += 4;
    else break;
  }
  return n;
};

const pad = (n) => "    ".repeat(Math.max(0, n));

/* Impor 要求 elif / else 紧接在 } 同一行（实测：单独成行报 E2002），
   所以关闭花括号后如果紧接着是分支头，要把它们合并成 "} elif ... {" */
function emitHeaderMerged(out, text, depth) {
  const last = out[out.length - 1];
  const brace = pad(depth) + "}";
  if (last === brace && /^(elif\b|else\b)/.test(text)) {
    out[out.length - 1] = brace + " " + text;
    return;
  }
  out.push(pad(depth) + text);
}

/* ============================================================
   1. Python → Impor
   ============================================================ */
function py2impor(src) {
  const warnings = [];
  const out = [];
  const stack = [{ indent: 0, names: new Set() }];
  let depth = 0;
  let skipping = null;              // 整块注释时的缩进
  let mapped = 0;
  const warn = (line, msg) => warnings.push({ line, msg });

  const declared = (name) => stack.some((s) => s.names.has(name));

  const lines = src.replace(/\r/g, "").split("\n");

  for (let i = 0; i < lines.length; i++) {
    const raw = lines[i];
    const t = raw.trim();
    const lineNo = i + 1;
    if (!t) { out.push(""); continue; }

    const indent = indentOf(raw);

    if (skipping !== null) {
      if (indent > skipping) { out.push(pad(depth) + "// " + t); continue; }
      skipping = null;
    }

    // 收块：同级或更浅的缩进都要关闭
    while (stack.length > 1 && indent <= stack[stack.length - 1].indent) {
      stack.pop();
      depth--;
      out.push(pad(depth) + "}");
    }

    // 块头
    if (isBlockHeader(t)) {
      const head = t.replace(/:\s*$/, "").trim();
      const kw = (head.match(/^(\w+)/) || [])[1] || "";
      const conv = pyHeader(head, kw, lineNo, warn);
      if (conv === null) {
        skipping = indent;
        out.push(pad(depth) + "// [未转换] " + head + ":");
        continue;
      }
      emitHeaderMerged(out, conv, depth);
      stack.push({ indent, names: new Set() });      depth++;
      mapped++;
      continue;
    }

    const st = pyStatement(t, lineNo, warn, declared);
    if (st === null) { out.push(pad(depth) + "// [未转换] " + t); continue; }
    if (st.declare) stack[stack.length - 1].names.add(st.declare);
    out.push(pad(depth) + st.code);
    mapped++;
  }

  while (stack.length > 1) { stack.pop(); depth--; out.push(pad(depth) + "}"); }

  return { code: tidy(out), warnings, mapped };
}

function tidy(lines) {
  let text = lines.join("\n");
  text = text.replace(/\n{3,}/g, "\n\n").replace(/\s+\n/g, "\n");
  return text.trimEnd() + "\n";
}

function isBlockHeader(t) {
  if (!/:\s*$/.test(t)) return false;
  if (/^[)\]}]/.test(t)) return false;
  return /^(def|class|if|elif|else|for|while|with|try|except|finally|async|match|case)\b/.test(t);
}

function pyHeader(head, kw, lineNo, warn) {
  if (kw === "def") {
    const m = head.match(/^def\s+([A-Za-z_][\w]*)\s*\(([^)]*)\)$/);
    if (!m) { warn(lineNo, "def 形式无法解析，已注释"); return null; }
    const params = m[2].trim().split(",").map((p) => p.trim()).filter(Boolean);
    for (const p of params) {
      if (!/^[A-Za-z_][\w]*$/.test(p)) {
        warn(lineNo, "参数含默认值 / *args / 类型注解，Impor 3.12 不支持，已整块注释");
        return null;
      }
    }
    return `func ${m[1]}(${params.join(", ")}) {`;
  }
  if (kw === "if") return `if ${pyExpr(head.slice(2), lineNo, warn)} {`;
  if (kw === "elif") return `elif ${pyExpr(head.slice(4), lineNo, warn)} {`;
  if (kw === "else") return "else {";
  if (kw === "while") return `while ${pyExpr(head.slice(5), lineNo, warn)} {`;
  if (kw === "for") {
    const m = head.match(/^for\s+(.+?)\s+in\s+(.+)$/);
    if (!m) { warn(lineNo, "for 形式无法解析，已注释"); return null; }
    return `for ${m[1].trim()} in ${pyExpr(m[2], lineNo, warn)} {`;
  }
  warn(lineNo, `${kw} 在 Impor 3.12 不可用或未验证（本工具不猜语法），已整块注释`);
  return null;
}

function pyStatement(t, lineNo, warn, declared) {
  if (t === "pass") return { code: "// pass" };
  if (t === "break" || t === "continue") return { code: t };

  if (/^return\b/.test(t)) {
    const rest = t.slice(6).trim();
    return { code: rest ? `return ${pyExpr(rest, lineNo, warn)}` : "return" };
  }

  if (/^import\s+/.test(t)) {
    const mod = t.slice(7).trim();
    if (mod.startsWith("std.") || mod.startsWith("std/")) {
      return { code: `import ${mod.replace("/", ".")}` };
    }
    warn(lineNo, `import ${mod}：Python 模块无法映射，已注释`);
    return null;
  }
  if (/^from\s+/.test(t)) { warn(lineNo, "from ... import 无法映射，已注释"); return null; }

  // 不支持的语法形态先拦掉
  if (/^async\s+/.test(t) || /\bawait\b/.test(t)) { warn(lineNo, "async / await 未实现，已注释"); return null; }
  if (/\bwith\b/.test(t) && /^with\b/.test(t)) { warn(lineNo, "with 资源协议未实现，已注释"); return null; }

  if (/^print\s*\(/.test(t) && /(sep|end|file)\s*=/.test(t)) {
    warn(lineNo, "print 的 sep / end / file 参数未支持，已忽略");
    const inner = t.replace(/^print\s*\(/, "").replace(/\)\s*$/, "");
    const args = splitArgs(inner).filter((a) => !/(sep|end|file)\s*=/.test(a));
    return { code: `print(${args.map((a) => pyExpr(a, lineNo, warn)).join(", ")})` };
  }

  const appendM = t.match(/^([A-Za-z_][\w]*)\s*\.\s*append\s*\((.+)\)$/);
  if (appendM) {
    return { code: `${appendM[1]} += [${pyExpr(appendM[2], lineNo, warn)}]` };
  }

  const augM = t.match(/^([A-Za-z_][\w]*)\s*([+\-*/%])=\s*(.+)$/);
  if (augM) {
    return { code: `${augM[1]} = ${augM[1]} ${augM[2]} (${pyExpr(augM[3], lineNo, warn)})` };
  }

  const asM = t.match(/^([A-Za-z_][\w]*)\s*=\s*(.+)$/);
  if (asM) {
    const value = asM[2];
    if (/^([A-Za-z_][\w]*)\s*=/.test(value)) {
      warn(lineNo, "链式赋值无法判定类型，已注释");
      return null;
    }
    const name = asM[1];
    const code = declared(name)
      ? `${name} = ${pyExpr(value, lineNo, warn)}`
      : `var ${name} = ${pyExpr(value, lineNo, warn)}`;
    return { code, declare: declared(name) ? null : name };
  }

  return { code: pyExpr(t, lineNo, warn) };
}

function pyExpr(s, lineNo, warn) {
  let x = String(s).trim();

  // f-string：只处理单层插值
  x = x.replace(/f"([^"]*)"/g, (m, body) => {
    const segs = [];
    const parts = body.split(/\{([^{}]+)\}/);
    parts.forEach((seg, idx) => {
      if (!seg) return;
      if (idx % 2 === 1) segs.push(`to_str(${seg.trim()})`);
      else segs.push(JSON.stringify(seg));
    });
    return segs.length ? segs.join(" + ") : '""';
  });

  // 字面量
  x = x.replace(/\bTrue\b/g, "true").replace(/\bFalse\b/g, "false").replace(/\bNone\b/g, "null");
  x = x.replace(/\bis\s+not\s+null\b/g, "!= null").replace(/\bis\s+null\b/g, "== null");

  // 内建与字符串方法
  x = x.replace(/\bstr\s*\(/g, "to_str(");
  x = x.replace(/([A-Za-z_][\w]*)\s*\.\s*replace\s*\(([^()]*)\)/g, "strreplace($1, $2)");
  if (/\bfloat\s*\(/.test(x)) warn(lineNo, "float() 未验证，原样保留");
  if (/\.upper\s*\(|\.lower\s*\(|\.strip\s*\(|\.split\s*\(|\.join\s*\(/.test(x)) {
    warn(lineNo, "字符串方法 .upper/.lower/.strip/.split/.join 在 Impor 无对应内建，原样保留（运行可能报错）");
  }
  if (/\*\*/.test(x)) warn(lineNo, "** 乘方未验证，原样保留");
  if (/\/\//.test(x)) warn(lineNo, "// 整除未验证，原样保留");
  if (/lambda/.test(x)) warn(lineNo, "lambda 未验证，原样保留");

  return x;
}

/* ============================================================
   2. Impor → Python
   ============================================================ */
function impor2py(src) {
  const warnings = [];
  const out = [];
  let depth = 0, mapped = 0;
  const warn = (line, msg) => warnings.push({ line, msg });
  const lines = src.replace(/\r/g, "").split("\n");

  for (let i = 0; i < lines.length; i++) {
    const t = lines[i].trim();
    const lineNo = i + 1;
    if (!t) { out.push(""); continue; }

    if (t === "}") { depth = Math.max(0, depth - 1); continue; }

    // } elif c {   } else {
    let m = t.match(/^\}\s*(else\s+if|elif)\s+(.+?)\s*\{\s*$/);
    if (m) {
      depth = Math.max(0, depth - 1);
      out.push(pad(depth) + `${m[1] === "else if" ? "elif" : m[1]} ${pySide(m[2], lineNo, warn)}:`);
      depth++;
      continue;
    }
    if (/^\}\s*else\s*\{\s*$/.test(t)) {
      depth = Math.max(0, depth - 1);
      out.push(pad(depth) + "else:");
      depth++;
      continue;
    }

    if (/\{\s*$/.test(t)) {
      const head = t.replace(/\{\s*$/, "").trim();
      const conv = headerPy(head, lineNo, warn);
      out.push(pad(depth) + (conv === null ? "# [未转换] " + head : conv));
      if (conv !== null) mapped++;
      depth++;
      continue;
    }

    out.push(pad(depth) + stmtPy(t, lineNo, warn));
    mapped++;
  }

  return { code: tidy(out), warnings, mapped };
}

function headerPy(head, lineNo, warn) {
  if (/^(func|def)\s+/.test(head)) return head.replace(/^(func|def)\s+/, "def ") + ":";
  if (/^for\s+/.test(head)) return head + ":";
  if (/^while\s+/.test(head)) return `while ${pySide(head.slice(5), lineNo, warn)}:`;
  if (/^if\s+/.test(head)) return `if ${pySide(head.slice(2), lineNo, warn)}:`;
  if (/^elif\s+/.test(head)) return `elif ${pySide(head.slice(4), lineNo, warn)}:`;
  if (head === "else") return "else:";
  if (/^class\s+/.test(head)) { warn(lineNo, "class 与 Python 类语义不同，已按 class 原样保留（需人工核对）"); return head + ":"; }
  if (/^(match|try|catch|defer|async|await|enum|struct)\b/.test(head)) {
    warn(lineNo, `${head.split(/\s/)[0]} 在 Python 无等价结构，已注释`);
    return null;
  }
  return head + ":";
}

function stmtPy(t, lineNo, warn) {
  let x = t;
  x = x.replace(/^(var|const|let)\s+/, (mm) => {
    if (mm.trim() === "const") warn(lineNo, "const 无 Python 等价只读语义，已按普通变量输出");
    return "";
  });
  return pySide(x, lineNo, warn);
}

function pySide(s, lineNo, warn) {
  let x = String(s).trim();
  x = x.replace(/\btrue\b/g, "True").replace(/\bfalse\b/g, "False").replace(/\bnull\b/g, "None");
  x = x.replace(/\bto_str\s*\(/g, "str(");
  x = x.replace(/strcut\s*\(\s*([A-Za-z_][\w]*)\s*,\s*([^,]+?)\s*,\s*([^)]+?)\s*\)/g, "$1[$2:$3]");
  x = x.replace(/strreplace\s*\(\s*([A-Za-z_][\w]*)\s*,\s*([^,]+?)\s*,\s*([^)]+?)\s*\)/g, "$1.replace($2, $3)");
  x = x.replace(/strjoin\s*\(\s*([^,]+?)\s*,\s*([^)]+?)\s*\)/g, "$2.join($1)");
  x = x.replace(/fileread\s*\(([^)]*)\)/g, (m, a) => { warn(lineNo, "fileread → open().read()，编码与路径语义不完全等价"); return `open(${a}).read()`; });
  x = x.replace(/filewrite\s*\(([^,]+),([^)]*)\)/g, (m, a, b) => { warn(lineNo, "filewrite → open('w').write()，编码语义不完全等价"); return `open(${a}, "w").write(${b})`; });
  x = x.replace(/^import\s+(std\.[\w.]+)(?:\s+as\s+\w+)?\s*$/g, "# import $1（Impor 模块，Python 无对应）");
  return x;
}

/* ============================================================
   3. C → Impor
   ============================================================ */
/* 把压成一行的 C 拆成按语句分行：只在括号外切 { } ;（不碰 for 头里的分号与字符串） */
function explodeC(src) {
  let out = "", paren = 0, quote = null;
  for (let i = 0; i < src.length; i++) {
    const c = src[i];
    if (quote) {
      out += c;
      if (c === quote && src[i - 1] !== "\\") quote = null;
      continue;
    }
    if (c === '"' || c === "'") { quote = c; out += c; continue; }
    if (c === "(") paren++;
    else if (c === ")") paren = Math.max(0, paren - 1);
    if (paren === 0 && (c === "{" || c === "}" || c === ";")) { out += c + "\n"; continue; }
    out += c;
  }
  return out;
}

const TYPE_ALT = "int|long|short|char|float|double|void|unsigned|signed|size_t|bool|int64_t|int32_t|uint64_t|uint32_t|long long";
const TYPE_RE = new RegExp("^(?:static\\s+|const\\s+)*((?:" + TYPE_ALT + ")\\s*(?:long\\s*)?)(\\*+)?\\s*([A-Za-z_][\\w]*)\\s*");
const IS_TYPE_START = new RegExp("^(?:static\\s+|const\\s+)*(?:" + TYPE_ALT + ")\\b");

function c2impor(src) {
  const warnings = [];
  const out = ["// C → Impor（常见子集；未转换项见警告清单）", ""];
  let depth = 0, mapped = 0, hasMain = false;
  const warn = (line, msg) => warnings.push({ line, msg });

  src = src.replace(/\/\*[\s\S]*?\*\//g, (m) => m.replace(/[^\n]/g, " "));
  src = explodeC(src);
  const lines = src.replace(/\r/g, "").split("\n");

  for (let i = 0; i < lines.length; i++) {
    let t = lines[i].trim();
    const lineNo = i + 1;
    if (!t) { out.push(""); continue; }

    if (/^#include/.test(t)) continue;
    if (/^#define/.test(t)) {
      const m = t.match(/^#define\s+([A-Za-z_][\w]*)\s+(.+)$/);
      if (m && !m[2].includes("(")) { out.push(pad(depth) + `const ${m[1]} = ${cExpr(m[2])}`); mapped++; continue; }
      warn(lineNo, "#define 函数式宏无法映射，已跳过");
      continue;
    }
    if (/^#/.test(t)) { warn(lineNo, "预处理指令已跳过"); continue; }

    // 先消化行首的闭括号
    let closed = 0;
    while (t.startsWith("}")) { closed++; t = t.slice(1).trim(); }
    for (let k = 0; k < closed; k++) { if (depth > 0) depth--; out.push(pad(depth) + "}"); }
    if (!t) continue;

    // else / else if
    if (/^else\s+if\s*\(/.test(t)) {
      const cond = t.replace(/^else\s+if\s*\(/, "").replace(/\)\s*\{?\s*$/, "");
      emitHeaderMerged(out, `elif ${cExpr(cond)} {`, depth);
      depth++; mapped++; continue;
    }
    if (/^else\b/.test(t)) { emitHeaderMerged(out, "else {", depth); depth++; continue; }

    // 函数定义（含 main）
    const fm = t.match(new RegExp(TYPE_RE.source + "\\(([^)]*)\\)\\s*(\\{)?"));
    if (fm) {
      const name = fm[3];
      const params = splitArgs(fm[4] || "").map(stripType).filter(Boolean);
      const simple = params.every((p) => /^[A-Za-z_][\w]*$/.test(p));
      if (name === "main") {
        out.push(pad(depth) + "func main() {");
        hasMain = true;
      } else if (simple) {
        out.push(pad(depth) + `func ${name}(${params.join(", ")}) {`);
      } else {
        warn(lineNo, `函数 ${name} 的指针 / 数组参数无法保留，已简化`);
        out.push(pad(depth) + `func ${name}(${params.map((p) => p.replace(/\W/g, "")).join(", ")}) {`);
      }
      depth++; mapped++; continue;
    }

    // for
    if (/^for\s*\(/.test(t)) {
      const parts = t.match(/^for\s*\(([\s\S]*)\)\s*\{?/);
      if (parts) {
        const three = parts[1].match(/(.+?);(.+?);(.+)$/);
        if (three) {
          const init = three[1].trim().replace(new RegExp("^(?:const\\s+)?(?:" + TYPE_ALT + ")\\s*"), "");
          const cond = three[2].trim();
          const step = three[3].trim();
          const vm = init.match(/^([A-Za-z_][\w]*)\s*=\s*(.+)$/);
          const cm = cond.match(/^([A-Za-z_][\w]*)\s*(<=|<)\s*(.+)$/);
          if (vm && cm && vm[1] === cm[1] && new RegExp("^" + vm[1] + "\\s*(\\+\\+|\\+=\\s*1|=\\s*" + vm[1] + "\\s*\\+\\s*1)$").test(step)) {
            const end = cm[2] === "<=" ? `(${cExpr(cm[3])}) + 1` : cExpr(cm[3]);
            out.push(pad(depth) + `for ${vm[1]} in range(${cExpr(vm[2])}, ${end}) {`);
            depth++; mapped++; continue;
          }
        }
      }
      warn(lineNo, "for 循环不是标准计数形式，已注释");
      out.push(pad(depth) + "// [未转换] " + t);
      continue;
    }

    if (/^while\s*\(/.test(t)) {
      const cond = t.replace(/^while\s*\(/, "").replace(/\)\s*\{?\s*$/, "");
      out.push(pad(depth) + `while ${cExpr(cond)} {`);
      depth++; mapped++; continue;
    }
    if (/^if\s*\(/.test(t)) {
      const cond = t.replace(/^if\s*\(/, "").replace(/\)\s*\{?\s*$/, "");
      out.push(pad(depth) + `if ${cExpr(cond)} {`);
      depth++; mapped++; continue;
    }

    if (/^(printf|fprintf|puts)\s*\(/.test(t)) {
      const conv = printfToPrint(t, lineNo, warn);
      if (conv) { out.push(pad(depth) + conv); mapped++; continue; }
    }

    if (/^return\b/.test(t)) {
      const rest = t.replace(/^return\s*/, "").replace(/;\s*$/, "").trim();
      out.push(pad(depth) + (rest ? `return ${cExpr(rest)}` : "return"));
      mapped++; continue;
    }

    // 指针 / 结构体 / 动态内存：明确不放行
    if (/\b(malloc|calloc|realloc|free|typedef|struct|union|sizeof)\b|\*\s*[A-Za-z_]|->/.test(t)) {
      warn(lineNo, "指针 / 结构体 / 动态内存 / sizeof 无法映射到 Impor，已注释");
      out.push(pad(depth) + "// [未转换] " + t);
      continue;
    }

    // 变量声明
    if (IS_TYPE_START.test(t)) {
      const dm = t.match(new RegExp(TYPE_RE.source + "(?:\\[([^\\]]*)\\])?\\s*(?:=\\s*([\\s\\S]*?))?;"));
      if (dm) {
        const dim = dm[4], value = (dm[5] || "").trim();
        let init = "0";
        if (value) init = value.startsWith("{") ? "[" + value.replace(/^\{\s*/, "").replace(/\s*\}$/, "") + "]" : cExpr(value);
        else if (dim !== undefined) { warn(lineNo, `定长数组 ${dm[3]} 已初始化为空数组`); init = "[]"; }
        out.push(pad(depth) + `var ${dm[3]} = ${init}`);
        mapped++; continue;
      }
    }

    out.push(pad(depth) + cExpr(t.replace(/;\s*$/, "")));
    mapped++;
  }

  while (depth > 0) { depth--; out.push(pad(depth) + "}"); }
  if (hasMain) { out.push(""); out.push("main()"); }

  return { code: tidy(out), warnings, mapped };
}

/* 调用处自动补数组长度实参（定义处跳过） */
function injectLengths(code, name, info) {
  let idx = 0, result = "";
  while (true) {
    const p = code.indexOf(name + "(", idx);
    if (p < 0) break;
    const before = code.slice(Math.max(0, p - 14), p);
    if (/long long \*?\s*$/.test(before)) {
      result += code.slice(idx, p + name.length + 1);
      idx = p + name.length + 1;
      continue;
    }
    let q = p + name.length + 1, d = 1;
    while (q < code.length && d > 0) {
      if (code[q] === "(") d++;
      else if (code[q] === ")") d--;
      q++;
    }
    const args = splitArgs(code.slice(p + name.length + 1, q - 1));
    const lens = [];
    info.order.forEach((pn, i) => {
      if (!info.arr.has(pn)) return;
      const a = (args[i] || "").trim();
      lens.push(/^[A-Za-z_][\w]*$/.test(a) ? `(long long)(sizeof(${a}) / sizeof(${a}[0]))` : "(long long)0");
    });
    result += code.slice(idx, p) + name + "(" + args.concat(lens).join(", ") + ")";
    idx = q;
  }
  return result + code.slice(idx);
}

function cExpr(s) {
  let x = String(s).trim();
  x = x.replace(/\bNULL\b/g, "null");
  x = x.replace(/&&/g, "and").replace(/\|\|/g, "or");
  x = x.replace(/!(?!=)/g, "not ");
  x = x.replace(/\(void\)/g, "");
  x = x.replace(/\bstrlen\s*\(([^)]*)\)/g, "len($1)");
  return x;
}

/* 去掉 C 参数里的类型，只留名字 */
function stripType(p) {
  let s = String(p).trim().replace(/^(?:const|static)\s+/g, "");
  s = s.replace(new RegExp("^(?:" + TYPE_ALT + ")\\s*(?:long\\s*)*(?:const|signed|unsigned)?\\s*\\*+\\s*(?:const\\s+)?", ""), "");
  s = s.replace(new RegExp("^(?:" + TYPE_ALT + ")\\s*(?:long\\s*)*\\s*(?:const|signed|unsigned)?\\s+", ""), "");
  return s.trim();
}

function printfToPrint(t, lineNo, warn) {
  const m = t.match(/^(printf|fprintf|puts)\s*\(([\s\S]*)\)\s*;?\s*$/);
  if (!m) return null;
  let args = splitArgs(m[2]);
  if (m[1] === "puts") {
    if (!args.length) return 'print("")';
    return `print(${cExpr(args[0])})`;
  }
  if (m[1] === "fprintf") { args = args.slice(1); warn(lineNo, "fprintf 的流参数已丢弃（Impor print 只到 stdout）"); }
  if (!args.length) return 'print("")';

  const fmtArg = args[0];
  if (!/^"[^"]*"$/.test(fmtArg)) {
    warn(lineNo, "printf 格式串不是字面量，已整体转成 print");
    return `print(${args.map((a) => cExpr(a)).join(", ")})`;
  }
  const fmt = fmtArg.slice(1, -1);
  const rest = args.slice(1).map((a) => cExpr(a));
  const segs = [];
  let idx = 0, buf = "", mm;
  const re = /%[-+ 0#]*\d*(?:\.\d+)?(l{1,2}|h|z|ll)?([diouxXeEfgGcspr])|%%/g;
  while ((mm = re.exec(fmt))) {
    buf += fmt.slice(idx, mm.index).replace(/\\n/g, "").replace(/\\t/g, "    ");
    idx = mm.index + mm[0].length;
    if (mm[0] === "%%") { buf += "%"; continue; }
    if (buf) { segs.push(JSON.stringify(buf)); buf = ""; }
    if (rest.length) segs.push(rest.shift());
    else { warn(lineNo, "格式串占位符多于参数"); segs.push('""'); }
  }
  buf += fmt.slice(idx).replace(/\\n/g, "").replace(/\\t/g, "    ");
  if (buf) segs.push(JSON.stringify(buf));
  return segs.length ? `print(${segs.join(", ")})` : 'print("")';
}

/* ============================================================
   4. Impor → C
   ============================================================ */
function impor2c(src) {
  const warnings = [];
  const vars = new Map();
  const out = [
    "/* Impor → C（结构级转换，类型为启发式推断，需人工核对） */",
    "#include <stdio.h>",
    "#include <string.h>",
    "",
  ];
  let depth = 0, mapped = 0;
  const warn = (line, msg) => warnings.push({ line, msg });
  const lines = src.replace(/\r/g, "").split("\n");

  /* 预扫描：函数体内被下标访问的参数，在 C 里必须降级成指针 + 追加长度参数 */
  const arrayParams = new Map(); // 函数名 -> { arr:Set, order:[参数名] }
  for (let i = 0; i < lines.length; i++) {
    const h = lines[i].trim().match(/^(func|def)\s+([A-Za-z_][\w]*)\s*\(([^)]*)\)\s*\{/);
    if (!h) continue;
    let d = 1, j = i + 1;
    const body = [];
    while (j < lines.length && d > 0) {
      const s = lines[j];
      body.push(s);
      d += (s.match(/\{/g) || []).length - (s.match(/\}/g) || []).length;
      j++;
    }
    const order = splitArgs(h[3] || "");
    const bodyText = body.join("\n");
    const arr = new Set(
      order.filter(
        (p) =>
          new RegExp("\\b" + p + "\\s*\\[").test(bodyText) ||
          new RegExp("\\bfor\\s+[A-Za-z_][\\w]*\\s+in\\s+" + p + "\\s*\\{").test(bodyText) ||
          new RegExp("len\\s*\\(\\s*" + p + "\\s*\\)").test(bodyText)
      )
    );
    if (arr.size) arrayParams.set(h[2], { arr, order });
  }
  const ptrNames = new Set();

  const typeOf = (n) => {
    const k = vars.get(n);
    if (k === "str") return "const char *";
    if (k === "dbl") return "double";
    return "long long";
  };

  for (let i = 0; i < lines.length; i++) {
    const t0 = lines[i].trim();
    const lineNo = i + 1;
    if (!t0) { out.push(""); continue; }

    if (/^(\/\/|#)/.test(t0)) { out.push(pad(depth) + t0.replace(/^#/, "//")); continue; }
    if (/^import\b/.test(t0)) { warn(lineNo, "import 在 C 无对应，已注释"); out.push(pad(depth) + "// [未转换] " + t0); continue; }

    if (t0 === "}") { depth = Math.max(0, depth - 1); out.push(pad(depth) + "}"); continue; }

    let m = t0.match(/^\}\s*elif\s+(.+?)\s*\{\s*$/);
    if (m) {
      depth = Math.max(0, depth - 1);
      out.push(pad(depth) + "}");
      out.push(pad(depth) + `else if (${cSide(m[1])}) {`);
      depth++; continue;
    }
    if (/^\}\s*else\s*\{\s*$/.test(t0)) {
      depth = Math.max(0, depth - 1);
      out.push(pad(depth) + "}");
      out.push(pad(depth) + "else {");
      depth++; continue;
    }

    const fm = t0.match(/^(func|def)\s+([A-Za-z_][\w]*)\s*\(([^)]*)\)\s*\{/);
    if (fm) {
      const name = fm[2];
      const params = splitArgs(fm[3] || "");
      const info = arrayParams.get(name);
      const arr = (info && info.arr) || new Set();
      if (name === "main") {
        out.push(pad(depth) + "int main(void) {");
      } else {
        const decl = params.map((p) => (arr.has(p) ? `const long long *${p}` : `long long ${p}`));
        const lens = params.filter((p) => arr.has(p)).map((p) => `long long ${p}_len`);
        const all = decl.concat(lens);
        out.push(pad(depth) + `long long ${name}(${all.join(", ") || "void"}) {`);
        params.forEach((p) => {
          vars.set(p, arr.has(p) ? "arr" : "num");
          if (arr.has(p)) ptrNames.add(p);
        });
        if (arr.size) warn(lineNo, "数组参数已改成 const long long * 并追加 _len 长度参数，调用处自动补 sizeof");
        else if (params.length) warn(lineNo, "函数参数统一按 long long 声明；字符串参数请人工改成 const char *");
      }
      depth++; mapped++; continue;
    }

    const frm = t0.match(/^for\s+([A-Za-z_][\w]*)\s+in\s+(.+?)\s*\{/);
    if (frm) {
      const v = frm[1], iter = frm[2].trim();
      const rm = iter.match(/^range\s*\(\s*(.+?)\s*(?:,\s*(.+?))?\s*\)$/);
      if (rm) {
        const start = rm[2] ? rm[1] : "0";
        const end = rm[2] ? rm[2] : rm[1];
        out.push(pad(depth) + `for (long long ${v} = ${cSide(start)}; ${v} < ${cSide(end)}; ${v}++) {`);
      } else if (ptrNames.has(iter)) {
        out.push(pad(depth) + `for (long long _i = 0; _i < ${iter}_len; _i++) {`);
        out.push(pad(depth + 1) + `long long ${v} = ${iter}[_i];`);
      } else {
        warn(lineNo, `for ${v} in ${iter}：C 无迭代器，已改下标循环（长度请人工确认）`);
        out.push(pad(depth) + `for (long long _i = 0; _i < (long long)(sizeof(${iter}) / sizeof(${iter}[0])); _i++) {`);
        out.push(pad(depth + 1) + `long long ${v} = ${iter}[_i];`);
      }
      vars.set(v, "num");
      depth++; mapped++; continue;
    }

    const wm = t0.match(/^while\s+(.+?)\s*\{/);
    if (wm) { out.push(pad(depth) + `while (${cSide(wm[1])}) {`); depth++; mapped++; continue; }

    const im = t0.match(/^if\s+(.+?)\s*\{/);
    if (im) { out.push(pad(depth) + `if (${cSide(im[1])}) {`); depth++; mapped++; continue; }

    const em = t0.match(/^elif\s+(.+?)\s*\{/);
    if (em) { out.push(pad(depth) + `else if (${cSide(em[1])}) {`); depth++; continue; }

    if (t0 === "else {") { out.push(pad(depth) + "else {"); depth++; continue; }

    if (/^print\s*\(/.test(t0)) {
      const inner = t0.replace(/^print\s*\(/, "").replace(/\)\s*$/, "");
      const args = splitArgs(inner);
      if (!args.length) { out.push(pad(depth) + 'printf("\\n");'); mapped++; continue; }
      const specs = args.map((a) => {
        const k = guessType(a);
        return k === "str" ? "%s" : k === "dbl" ? "%g" : "%lld";
      });
      out.push(pad(depth) + `printf("${specs.join(" ")}\\n", ${args.map(cSide).join(", ")});`);
      mapped++; continue;
    }

    if (/^return\b/.test(t0)) {
      const rest = t0.replace(/^return\s*/,"").replace(/;?\s*$/, "").trim();
      out.push(pad(depth) + (rest ? `return ${cSide(rest)};` : "return;"));
      mapped++; continue;
    }

    const asm = t0.match(/^(var|const|let)\s+([A-Za-z_][\w]*)\s*=\s*([\s\S]*)$/);
    if (asm) {
      const name = asm[2], val = asm[3].trim();
      if (val.startsWith("{")) {
        warn(lineNo, "字典字面量在 C 无等价结构，已注释（后续引用会失效）");
        out.push(pad(depth) + "// [未转换] " + t0);
        continue;
      }
      const kind = guessType(val);
      vars.set(name, kind);
      if (val.startsWith("[")) {
        const items = val.slice(1, -1).trim();
        const ik = items ? guessType(items.split(",")[0]) : "num";
        out.push(pad(depth) + `${ik === "str" ? "const char *" : "long long"} ${name}[] = {${items}};`);
        vars.set(name, "arr");
        mapped++; continue;
      }
      out.push(pad(depth) + `${typeOf(name)} ${name} = ${cSide(val)};`);
      mapped++; continue;
    }

    const pm = t0.match(/^([A-Za-z_][\w]*)\s*=\s*([\s\S]*)$/);
    if (pm) {
      const name = pm[1], val = pm[2];
      if (!vars.has(name)) vars.set(name, guessType(val));
      if (guessType(val) === "str" && /\w\s*\+/.test(val)) warn(lineNo, "字符串拼接在 C 里需要缓冲区，已原样输出（编译会失败，请改 sprintf）");
      out.push(pad(depth) + `${name} = ${cSide(val)};`);
      mapped++; continue;
    }

    out.push(pad(depth) + cSide(t0.replace(/;?\s*$/, "")) + ";");
    mapped++;
  }

  while (depth > 0) { depth--; out.push(pad(depth) + "}"); }

  let code = tidy(out);
  for (const [name, info] of arrayParams) code = injectLengths(code, name, info);
  code = wrapIntoMain(code);
  return { code, warnings, mapped };
}

/* Impor 的顶层语句在 C 里不能直接放文件作用域（非恒定初始化会编译失败），
   所以把函数定义留在全局，其余顶层语句统一收进 int main(void) */
function wrapIntoMain(code) {
  if (/\bint\s+main\s*\(/.test(code)) return code;
  const lines = code.split("\n");
  const pre = [], defs = [], body = [];
  let seenBody = false, i = 0;
  const isDef = (l) => /^\s*(?:(?:const\s+)?(?:long long|int|double|void|char)\s*\*?\s*[A-Za-z_][\w]*\s*\()/.test(l);
  while (i < lines.length) {
    const l = lines[i];
    if (!seenBody && (/^\s*#/.test(l) || /^\s*\/[\/*]/.test(l) || /^\s*$/.test(l))) { pre.push(l); i++; continue; }
    if (isDef(l)) {
      seenBody = true;
      let d = 0;
      const seg = [];
      for (; i < lines.length; i++) {
        seg.push(lines[i]);
        d += (lines[i].match(/{/g) || []).length - (lines[i].match(/}/g) || []).length;
        if (d === 0) { i++; break; }
      }
      defs.push(seg.join("\n"));
      continue;
    }
    seenBody = true;
    body.push(l);
    i++;
  }
  if (!body.some((x) => x.trim())) return code;
  const ind = (s) => "    " + s;
  return [].concat(pre, [""], defs, ["", "int main(void) {"], body.map((x) => (x.trim() ? ind(x) : x)), ["    return 0;", "}"].map(String)).join("\n");
}

function guessType(v) {
  const s = String(v).trim();
  if (/^["]/.test(s)) return "str";
  if (/^-?\d+\.\d+/.test(s)) return "dbl";
  if (/^\[/.test(s)) return "arr";
  if (/^(to_str|strcut|strreplace|strjoin)\s*\(/.test(s)) return "str";
  if (/^len\s*\(/.test(s)) return "num";
  return "num";
}

function cSide(s) {
  let x = String(s).trim();
  x = x.replace(/\btrue\b/g, "1").replace(/\bfalse\b/g, "0").replace(/\bnull\b/g, "NULL");
  x = x.replace(/\bnot\b/g, "!");
  x = x.replace(/\band\b/g, "&&").replace(/\bor\b/g, "||");
  x = x.replace(/\bto_str\s*\(/g, "(const char *)");
  x = x.replace(/\blen\s*\(\s*([A-Za-z_][\w]*)\s*\)/g, "(long long)(sizeof($1) / sizeof($1[0]))");
  return x;
}

/* ============================================================
   5. Scratch .sb3 → Impor
   ============================================================ */
async function sb3ToImpor(file) {
  const warnings = [];
  const buf = new Uint8Array(await file.arrayBuffer());
  const text = await extractProjectJson(buf);
  if (!text) throw new Error("没在 .sb3 里找到 project.json；请用 Scratch 3 重新保存，或解压后只贴 project.json。");

  const project = JSON.parse(text);
  const targets = project.targets || [];
  const stage = targets.find((t) => t.isStage);
  const sprites = targets.filter((t) => !t.isStage);
  const focus = sprites[0] || stage || { blocks: {} };
  const blocks = focus.blocks || {};
  const name = focus.name || "Stage";
  const body = [];
  let mapped = 0;
  const seen = new Set();
  const declared = new Set();

  const keyOf = (id) => Object.keys(blocks).indexOf(id) + 1;

  const emit = (id, d) => {
    let guard = 0;
    while (id && blocks[id] && guard++ < 500) {
      const b = blocks[id];
      const lineNo = keyOf(id);
      const op = b.opcode;

      if (op === "looks_say" || op === "looks_sayforsecs" || op === "looks_think") {
        body.push(pad(d) + `print(${inputText(b, "MESSAGE", blocks, warnings, lineNo)})`);
        mapped++;
      } else if (op === "control_repeat") {
        body.push(pad(d) + `for _n in range(0, ${inputText(b, "TIMES", blocks, warnings, lineNo)}) {`);
        emit(subStack(b, "SUBSTACK"), d + 1);
        body.push(pad(d) + "}");
      } else if (op === "control_repeat_until" || op === "control_forever") {
        warnings.push({ line: lineNo, msg: `${op} 的条件循环未映射，已改成固定 10 次` });
        body.push(pad(d) + "for _n in range(0, 10) {");
        emit(subStack(b, "SUBSTACK"), d + 1);
        body.push(pad(d) + "}");
      } else if (op === "control_if" || op === "control_if_else") {
        body.push(pad(d) + `if ${condText(b.inputs && b.inputs.CONDITION, blocks, warnings, lineNo)} {`);
        emit(subStack(b, "SUBSTACK"), d + 1);
        if (op === "control_if_else") {
          body.push(pad(d) + "} else {");
          emit(subStack(b, "SUBSTACK2"), d + 1);
        }
        body.push(pad(d) + "}");
      } else if (op === "data_setvariableto") {
        const vn = sanitize((b.fields && b.fields.VARIABLE && b.fields.VARIABLE[0]) || "v");
        body.push(pad(d) + (declared.has(vn) ? `${vn} = ${inputText(b, "VALUE", blocks, warnings, lineNo)}` : `var ${vn} = ${inputText(b, "VALUE", blocks, warnings, lineNo)}`));
        declared.add(vn);
        mapped++;
      } else if (op === "data_changevariableby") {
        const vn = sanitize((b.fields && b.fields.VARIABLE && b.fields.VARIABLE[0]) || "v");
        body.push(pad(d) + (declared.has(vn) ? `${vn} = ${vn} + (${inputText(b, "VALUE", blocks, warnings, lineNo)})` : `var ${vn} = 0`));
        if (!declared.has(vn)) { declared.add(vn); body.push(pad(d) + `${vn} = ${vn} + (${inputText(b, "VALUE", blocks, warnings, lineNo)})`); }
        mapped++;
      } else if (op === "control_wait") {
        warnings.push({ line: lineNo, msg: "control_wait 没有对应能力（Impor 无 sleep），已跳过" });
      } else if (!/^event_when/.test(op)) {
        if (!seen.has(op)) { seen.add(op); warnings.push({ line: lineNo, msg: `积木 ${op} 未映射，已跳过` }); }
      }
      id = b.next || null;
    }
  };

  const hats = Object.keys(blocks).filter((id) => {
    const b = blocks[id];
    return b && b.topLevel && /^event_when/.test(b.opcode);
  });
  if (!hats.length) warnings.push({ line: 0, msg: `角色「${name}」没有绿旗 / 点击类帽子积木，已生成空 main` });
  hats.forEach((id) => emit(id, 1));

  const header = [
    "// Scratch .sb3 → Impor",
    `// 源文件：${file.name}；角色 ${sprites.length} 个；转换角色：${name}`,
    "",
    "func main() {",
  ];
  const code = header
    .concat(body.length ? body : ['    print("这个角色没有可转换的积木")'])
    .concat(["}", "", "main()", ""]).join("\n");

  const extra = sprites.length > 1 ? [{ line: 0, msg: `项目有 ${sprites.length} 个角色，只转换了第一个（${name}）` }] : [];
  return { code, warnings: warnings.concat(extra), mapped };
}

function subStack(b, key) {
  const inp = b.inputs && b.inputs[key];
  if (!inp) return null;
  const raw = inp[1];
  return typeof raw === "string" ? raw : null;
}

function sanitize(n) {
  const s = String(n || "v").replace(/[^\w\u4e00-\u9fa5]/g, "_");
  return /^[A-Za-z_]/.test(s) ? s : "v_" + s;
}

function inputText(block, key, blocks, warnings, lineNo) {
  return valueOf(block.inputs && block.inputs[key], blocks, warnings, lineNo);
}

/* 递归解析积木输入：字面量 / 变量 / 表达式积木 */
function valueOf(inp, blocks, warnings, lineNo) {
  if (!inp) return '""';
  const raw = inp[1];
  if (typeof raw === "string") {
    if (blocks[raw] && blocks[raw].opcode) return reporterText(raw, blocks, warnings, lineNo);
    return /^-?\d+(\.\d+)?$/.test(raw) ? raw : JSON.stringify(raw);
  }
  if (Array.isArray(raw)) {
    const kind = raw[0];
    const v = raw[1];
    if ((kind === 12 || kind === 13) && typeof v === "string") return sanitize(v);
    if (Array.isArray(v)) return valueOf([kind, v[1]], blocks, warnings, lineNo);
    if (v === null || v === undefined) return '""';
    if (typeof v === "number") return String(v);
    if (typeof v === "string") {
      if (blocks[v] && blocks[v].opcode) return reporterText(v, blocks, warnings, lineNo);
      return /^-?\d+(\.\d+)?$/.test(v) ? v : JSON.stringify(v);
    }
  }
  return '""';
}

/* 表达式积木 → Impor 表达式 */
function reporterText(id, blocks, warnings, lineNo) {
  const b = blocks[id];
  if (!b || !b.opcode) return '""';
  const a = (k) => valueOf(b.inputs && b.inputs[k], blocks, warnings, lineNo);
  const bin = { operator_add: "+", operator_subtract: "-", operator_multiply: "*", operator_divide: "/" };
  if (bin[b.opcode]) return `(${a("NUM1")} ${bin[b.opcode]} ${a("NUM2")})`;
  const cmp = { operator_equals: "==", operator_gt: ">", operator_lt: "<" };
  if (cmp[b.opcode]) return `(${a("OPERAND1")} ${cmp[b.opcode]} ${a("OPERAND2")})`;
  if (b.opcode === "operator_and") return `(${a("OPERAND1")} and ${a("OPERAND2")})`;
  if (b.opcode === "operator_or") return `(${a("OPERAND1")} or ${a("OPERAND2")})`;
  if (b.opcode === "operator_not") return `(not ${a("OPERAND")})`;
  if (b.opcode === "operator_mod") return `(${a("NUM1")} - (${a("NUM1")} / ${a("NUM2")}) * ${a("NUM2")})`;
  if (b.opcode === "operator_length") return `len(${a("STRING")})`;
  warnings.push({ line: lineNo, msg: `表达式积木 ${b.opcode} 未映射，已按 0 处理` });
  return "0";
}

function condText(inp, blocks, warnings, lineNo) {
  if (!inp) return "(false)";
  return reporterText(inp[1], blocks, warnings, lineNo);
}

async function extractProjectJson(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  for (let i = 0; i + 30 < bytes.length; i++) {
    if (dv.getUint32(i, true) !== 0x04034b50) continue;
    const method = dv.getUint16(i + 8, true);
    const compSize = dv.getUint32(i + 18, true);
    const nameLen = dv.getUint16(i + 26, true);
    const extraLen = dv.getUint16(i + 28, true);
    let nm = "";
    for (let k = 0; k < nameLen; k++) nm += String.fromCharCode(bytes[i + 30 + k]);
    const dataStart = i + 30 + nameLen + extraLen;
    if (nm !== "project.json") { i = dataStart + compSize - 1; continue; }
    const payload = bytes.subarray(dataStart, dataStart + compSize);
    if (method === 0) return new TextDecoder().decode(payload);
    if (method === 8) return await inflateRaw(payload);
  }
  return null;
}

async function inflateRaw(payload) {
  const ds = new DecompressionStream("deflate-raw");
  const writer = ds.writable.getWriter();
  writer.write(payload);
  writer.close();
  const reader = ds.readable.getReader();
  const chunks = [];
  let done = false;
  while (!done) {
    const r = await reader.read();
    done = r.done;
    if (r.value) chunks.push(r.value);
  }
  const total = chunks.reduce((n, c) => n + c.length, 0);
  const merged = new Uint8Array(total);
  let off = 0;
  chunks.forEach((c) => { merged.set(c, off); off += c.length; });
  return new TextDecoder().decode(merged);
}

/* ============================================================
   6. 示例
   ============================================================ */
const EXAMPLES = {
  py: [
    "def total_price(items):",
    "    total = 0",
    "    for item in items:",
    "        if item > 0:",
    "            total = total + item",
    "    return total",
    "",
    "prices = [12, -3, 45, 0]",
    'print("明细:", prices)',
    "result = total_price(prices)",
    'print("总价:", result)',
    "if result > 50:",
    '    print("超过预算")',
    "elif result > 20:",
    '    print("正常")',
    "else:",
    '    print("偏小")',
    "",
  ].join("\n"),
  c: [
    "#include <stdio.h>",
    "",
    "int add(int a, int b) {",
    "    return a + b;",
    "}",
    "",
    "int main(void) {",
    "    int total = 0;",
    "    int i;",
    "    for (i = 0; i < 5; i++) {",
    "        total = add(total, i);",
    "    }",
    '    printf("total=%d\\n", total);',
    "    if (total > 8) {",
    '        printf("big\\n");',
    "    } else {",
    '        printf("small\\n");',
    "    }",
    "    return 0;",
    "}",
    "",
  ].join("\n"),
  impor: [
    "// Impor 3.12 实测语法",
    "import std.path as path",
    "",
    "func price(items) {",
    "    var total = 0",
    "    for item in items {",
    "        if item > 0 {",
    "            total = total + item",
    "        }",
    "    }",
    "    return total",
    "}",
    "",
    "var prices = [12, -3, 45, 0]",
    "var result = price(prices)",
    'print("总价:", result)',
    "if result > 50 {",
    '    print("超过预算")',
    "} elif result > 20 {",
    '    print("正常")',
    "} else {",
    '    print("偏小")',
    "}",
    "",
  ].join("\n")
};

/* ============================================================
   7. UI
   ============================================================ */
const el = {
  srcChips: document.getElementById("src-chips"),
  dstChips: document.getElementById("dst-chips"),
  src: document.getElementById("src-code"),
  dst: document.getElementById("dst-code"),
  rail: document.getElementById("rail"),
  mapped: document.getElementById("m-mapped"),
  warnCount: document.getElementById("m-warn"),
  warnList: document.getElementById("warn-list"),
  routeNote: document.getElementById("route-note"),
  convert: document.getElementById("btn-convert"),
  copy: document.getElementById("btn-copy"),
  download: document.getElementById("btn-download"),
  sample: document.getElementById("btn-sample"),
  importBtn: document.getElementById("btn-import"),
  fileSrc: document.getElementById("file-src"),
  srcNote: document.getElementById("m-src"),
  blocked: document.getElementById("blocked"),
  blockedWhy: document.getElementById("blocked-why"),
  blockedAlt: document.getElementById("blocked-alt")
};

/* ---------- 文件导入 / 导出 ---------- */
const EXTS = { py: ".py", c: ".c", impor: ".impor", exe: ".exe" };

function baseName(name) {
  return String(name || "")
    .replace(/^.*[\\/]/, "")
    .replace(/\.(pyw?|c|h|impor|txt|i\+\+)$/i, "")
    .trim();
}

function inferFmt(name) {
  const n = String(name || "").toLowerCase();
  if (n.endsWith(".py") || n.endsWith(".pyw")) return "py";
  if (n.endsWith(".c") || n.endsWith(".h")) return "c";
  if (n.endsWith(".impor") || n.endsWith(".i++")) return "impor";
  return null;
}

let srcFileName = null;

async function importFile(f) {
  if (!f) return;
  const text = await f.text();
  const fmt = inferFmt(f.name);
  if (fmt) state.src = fmt;
  srcFileName = f.name;
  state.base = baseName(f.name) || null;
  if (el.srcNote) el.srcNote.textContent = `输入：${f.name}（${(f.size / 1024).toFixed(1)} KB）`;
  el.src.value = text;
  refreshChips();
  convert();
  if (!fmt) {
    renderWarnings([{ line: 0, msg: `无法从文件名 ${f.name} 判断语言，已按当前选择的 ${FORMAT_NAME[state.src]} 解析；如果不对，请手动切换源格式。` }]);
  }
}

const key = () => state.src + ">" + state.dst;
const blockedInfo = () => {
  const r = ROUTES[key()];
  return r && r.ok ? null : (r || { why: "这个方向暂未提供。", alt: "" });
};

function setPressed(container, k) {
  container.querySelectorAll(".chip").forEach((c) => c.setAttribute("aria-pressed", String(c.dataset.fmt === k)));
}

function refreshChips() {
  setPressed(el.srcChips, state.src);
  setPressed(el.dstChips, state.dst);
  el.dstChips.querySelectorAll(".chip").forEach((c) => {
    const r = ROUTES[state.src + ">" + c.dataset.fmt];
    c.dataset.blocked = String(!(r && r.ok));
  });
  el.srcChips.querySelectorAll(".chip").forEach((c) => {
    const r = ROUTES[c.dataset.fmt + ">" + state.dst];
    c.dataset.blocked = String(!(r && r.ok));
  });
  el.sample.disabled = state.src === "exe";
  if (el.importBtn) el.importBtn.disabled = state.src === "exe";
  el.dst.readOnly = !!blockedInfo();
}

let railTimer = null;
function fireRail() {
  el.rail.classList.remove("is-firing");
  void el.rail.offsetWidth;
  el.rail.classList.add("is-firing");
  clearTimeout(railTimer);
  railTimer = setTimeout(() => el.rail.classList.remove("is-firing"), 720);
}

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
}

function renderWarnings(list) {
  state.lastWarn = list || [];
  const n = state.lastWarn.length;
  el.warnCount.textContent = n ? `警告 ${n} 条` : "无警告";
  el.warnCount.dataset.empty = String(n === 0);
  if (!n) { el.warnList.hidden = true; el.warnList.innerHTML = ""; return; }
  el.warnList.hidden = false;
  el.warnList.innerHTML = state.lastWarn.map((w) =>
    `<div class="warn-row"><span>${w.line ? "L" + w.line : "全局"}</span><span>${escapeHtml(w.msg)}</span></div>`
  ).join("");
}

function showBlocked(info) {
  el.blocked.hidden = false;
  el.blockedWhy.textContent = info.why || "";
  el.blockedAlt.textContent = info.alt || "";
  el.dst.value = "";
  el.mapped.textContent = "—";
  el.routeNote.textContent = "该方向不做";
  renderWarnings([]);
  el.copy.disabled = true;
  el.download.disabled = true;
}

function hideBlocked() {
  el.blocked.hidden = true;
  el.copy.disabled = false;
  el.download.disabled = false;
}

async function convert() {
  const blocked = blockedInfo();
  if (blocked) { showBlocked(blocked); return; }
  hideBlocked();

  const src = el.src.value;
  let r;

  try {
    if (state.src === "py" && state.dst === "impor") r = py2impor(src);
    else if (state.src === "c" && state.dst === "impor") r = c2impor(src);
    else if (state.src === "impor" && state.dst === "py") r = impor2py(src);
    else if (state.src === "impor" && state.dst === "c") r = impor2c(src);
    else {
      showBlocked({ why: "这个方向暂未提供。", alt: "" });
      return;
    }
  } catch (err) {
    el.dst.value = "// 转换失败：" + err.message;
    el.mapped.textContent = "—";
    el.routeNote.textContent = "转换失败";
    renderWarnings([{ line: 0, msg: err.message }]);
    return;
  }

  if (!src.trim() && state.src !== "sb3") {
    el.dst.value = "";
    el.mapped.textContent = "0";
    el.routeNote.textContent = "粘贴源码或载入示例开始";
    renderWarnings([]);
    return;
  }

  el.dst.value = r.code;
  el.mapped.textContent = String(r.mapped || 0);
  el.routeNote.textContent = `${FORMAT_NAME[state.src]} → ${FORMAT_NAME[state.dst]}`;
  renderWarnings(r.warnings);
  fireRail();
}

function download() {
  const text = el.dst.value;
  if (!text.trim()) return;
  const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = (state.base || "main") + (EXTS[state.dst] || ".txt");
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
  const old = el.download.textContent;
  el.download.textContent = "已下载";
  setTimeout(() => { el.download.textContent = old; }, 1600);
}

async function copyOut() {
  const text = el.dst.value;
  if (!text) return;
  try {
    await navigator.clipboard.writeText(text);
    el.copy.textContent = "已复制";
  } catch {
    el.dst.select();
    document.execCommand("copy");
    el.copy.textContent = "已复制";
  }
  setTimeout(() => { el.copy.textContent = "复制"; }, 1600);
}

function loadSample() {
  if (state.src === "exe") return;
  el.src.value = EXAMPLES[state.src] || "";
  state.base = null;
  if (el.srcNote) el.srcNote.textContent = "输入：示例代码";
  convert();
}

function bindChips(container, which) {
  container.addEventListener("click", (e) => {
    const chip = e.target.closest(".chip");
    if (!chip) return;
    state[which] = chip.dataset.fmt;
    refreshChips();
    if (which === "src") {
      state.base = null;
      if (el.srcNote) el.srcNote.textContent = state.src === "exe" ? "输入：不可导入" : "输入：手输 / 粘贴";
    }
    if (which === "src" && state.src !== "exe") el.src.value = EXAMPLES[state.src] || "";
    convert();
  });
}

bindChips(el.srcChips, "src");
bindChips(el.dstChips, "dst");

let debounce = null;
el.src.addEventListener("input", () => {
  clearTimeout(debounce);
  debounce = setTimeout(convert, 320);
});

el.convert.addEventListener("click", convert);
el.copy.addEventListener("click", copyOut);
el.download.addEventListener("click", download);
el.sample.addEventListener("click", loadSample);

el.importBtn.addEventListener("click", () => el.fileSrc.click());
el.fileSrc.addEventListener("change", () => {
  const f = el.fileSrc.files && el.fileSrc.files[0];
  importFile(f).catch((err) => {
    el.dst.value = "// 读取失败：" + err.message;
    renderWarnings([{ line: 0, msg: err.message }]);
  });
  el.fileSrc.value = "";
});

["dragenter", "dragover"].forEach((ev) =>
  el.src.addEventListener(ev, (e) => {
    e.preventDefault();
    el.src.classList.add("is-drop");
  })
);
["dragleave", "drop"].forEach((ev) =>
  el.src.addEventListener(ev, (e) => {
    e.preventDefault();
    el.src.classList.remove("is-drop");
  })
);
el.src.addEventListener("drop", (e) => {
  const f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
  if (f) importFile(f).catch((err) => renderWarnings([{ line: 0, msg: err.message }]));
});

el.src.value = EXAMPLES.py;
refreshChips();
convert();
