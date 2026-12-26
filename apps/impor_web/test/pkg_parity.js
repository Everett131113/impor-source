// pkg_parity.js —— 生态包在「native 后端」和「浏览器后端（imporc.js + impor_rt.js）」上对拍
//
//   node apps\impor_web\test\pkg_parity.js
//
// 做法：同一份源码（lib/webkit/webkit.impor + lib/filekit/filekit.impor + 一组调用），
// 一边交给 impor_native.exe run，一边交给 imporc.js 编译后 new Function 执行，
// 逐行比两边的输出。绿了才说明"包在两个后端上都对"，红了说明某端缺内建或语义不同。

const fs = require('fs');
const path = require('path');
const os = require('os');
const { execFileSync } = require('child_process');

const ROOT = path.resolve(__dirname, '..', '..', '..');
const WEB = path.join(ROOT, 'apps', 'impor_web');
const read = (p) => fs.readFileSync(p, 'utf8');

const CASES = [
  'print(html_escape("<b>&</b>"))',
  'print(attr_escape("a`b\\"c"))',
  'print(url_decode("%E4%B8%AD%E6%96%87+ok"))',
  'var q = query_parse("a=1&b=x+y&c=%E4%B8%AD")',
  'print(q["a"] + "|" + q["b"] + "|" + q["c"])',
  'print(mime_of("x.JS"))',
  'print(mime_of("a.bin"))',
  'print(status_text(200) + "|" + status_text(404) + "|" + status_text(418))',
  'print(ext("a/b/c.min.js"))',
  'print(stem("a/b/c.min.js"))',
  'print(dir("a/b/c.js"))',
  'print(base("a/b/c.impor"))',
  'print(join("a/b/", "/c.js"))',
  'print(normalize("a//b/c"))',
  'print(is_abs("/tmp/x"))',
  'print(ends_with("app.js", ".js"))',
  'print(chr(20013))',
  'print(ord("中"))',
  'print("abcdef"[1:3])',
  'print("abcdef"[2:])',
  'print("abcdef"[:2])',
  'var xs = []',
  'xs.append("k")',
  'xs.append("v")',
  'print(to_str(len(xs)) + ":" + xs[1])',
  'print(to_str(len(xs.append("z"))) + ":" + xs[2])',
].join('\n') + '\n';

const bundle = [
  '//@@file lib/webkit/webkit.impor',
  read(path.join(ROOT, 'lib', 'webkit', 'webkit.impor')),
  '//@@file lib/filekit/filekit.impor',
  read(path.join(ROOT, 'lib', 'filekit', 'filekit.impor')),
  '//@@file cases',
  CASES,
].join('\n');

const tmp = path.join(os.tmpdir(), 'pr', 'pkg_parity.impor');
fs.mkdirSync(path.dirname(tmp), { recursive: true });
fs.writeFileSync(tmp, bundle, 'utf8');

/* ---- native 侧 ---- */
let nativeOut = '';
let nativeErr = '';
try {
  nativeOut = execFileSync(path.join(ROOT, 'impor_native.exe'), ['run', tmp, '--quiet', '--ms', '90000'],
    { cwd: ROOT, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] });
} catch (e) {
  nativeErr = (e.stdout || '') + (e.stderr || '');
  nativeOut = nativeErr;
}

/* ---- JS 侧 ---- */
const el = () => ({
  style: {}, dataset: {}, childNodes: [], className: '', textContent: '', innerHTML: '',
  setAttribute() {}, getAttribute() { return null; }, removeAttribute() {},
  appendChild() {}, removeChild() {}, insertBefore() {}, replaceChild() {},
  addEventListener() {}, removeEventListener() {},
  classList: { add() {}, remove() {}, toggle() {}, contains() { return false; } }
});
global.window = global;
global.document = {
  createElement: el, createTextNode: el, createDocumentFragment: el,
  getElementById: () => el(), querySelector: () => el(), querySelectorAll: () => [],
  body: el(), documentElement: el(), addEventListener() {},
};
global.addEventListener = () => {};
global.location = { hash: '#/', href: 'http://localhost/' };

eval(read(path.join(WEB, 'compiler', 'imporc.js')));
eval(read(path.join(WEB, 'rt', 'impor_rt.js')));

const out = ImporCompiler.compile(bundle);
let jsOut = '';
if (out.errors.length) {
  jsOut = '编译失败:\n' + out.errors.slice(0, 5).map((e) => JSON.stringify(e)).join('\n');
} else {
  const lines = [];
  const oldPrint = global.__i.print;
  global.__i.print = (...a) => lines.push(a.map((x) => global.__i.to_str(x)).join(' '));
  try {
    new Function(out.js)();
  } catch (e) {
    lines.push('运行错误: ' + e.message);
  }
  global.__i.print = oldPrint;
  jsOut = lines.join('\n') + '\n';
}

/* ---- 比较 ---- */
const norm = (s) => s.replace(/\r\n/g, '\n').trimEnd().split('\n');
const a = norm(nativeOut);
const b = norm(jsOut);
const n = Math.max(a.length, b.length);
let diff = 0;
console.log('native 行数 ' + a.length + ' / js 行数 ' + b.length);
for (let i = 0; i < n; i++) {
  const same = a[i] === b[i];
  if (!same) diff++;
  console.log((same ? '  = ' : '  ≠ ') + (i + 1) + '  native=' + JSON.stringify(a[i]) + '  js=' + JSON.stringify(b[i]));
}
console.log('\n差异行：' + diff + ' / ' + n);
process.exit(diff === 0 ? 0 : 1);
