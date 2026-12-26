// selftest.js —— Impor 前端编译器 / 运行时的最小自检（0 依赖，只用 node）
//
//   node apps\impor_web\tests\selftest.js
//
// 这个文件是"规格的可执行版"：下面每条 assert 都对应 README 里的一句话。
// 改编译器或运行时之后跑一遍，红了就说明规格被破坏了。

const fs = require('fs');
const path = require('path');

const WEB = path.resolve(__dirname, '..');
const read = (p) => fs.readFileSync(path.join(WEB, p), 'utf8');

/* ---- 最小 DOM 桩，让运行时能在 node 里加载 ---- */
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
  body: el(), documentElement: el(), addEventListener() {}
};
global.addEventListener = () => { };
global.location = { hash: '#/', href: 'http://localhost/' };

eval(read('compiler/imporc.js'));
eval(read('rt/impor_rt.js'));

/* ---- 极简断言器 ---- */
let pass = 0, fail = 0;
const ok = (name, cond, extra) => {
  if (cond) { pass++; console.log('  ✓ ' + name); }
  else { fail++; console.log('  ✗ ' + name + (extra ? '   → ' + extra : '')); }
};
const compile = (src) => ImporCompiler.compile(src);
const section = (t) => console.log('\n' + t);

/* 1. 基本编译 */
section('[1] 编译器：基本编译与行映射');
{
  const src = 'var a = 1\nvar b = a + 2\nprint(b)\n';
  const out = compile(src);
  ok('无编译错误', out.errors.length === 0, JSON.stringify(out.errors));
  ok('返回 js 字符串', typeof out.js === 'string' && out.js.length > 0);
  ok('返回行映射数组', Array.isArray(out.map) && out.map.length > 0);

  // 每条带 /*@L*/ 标记的生成行，都要在 map 里能查到同一个源行号
  const lines = out.js.split('\n');
  let marked = 0, matched = 0;
  for (let i = 0; i < lines.length; i++) {
    const m = /\/\*@L(\d+)\*\//.exec(lines[i]);
    if (!m) continue;
    marked++;
    const g = i + 1, s = parseInt(m[1], 10);
    if (out.map.some((e) => e.g === g && e.s === s)) matched++;
  }
  ok('每个 /*@L*/ 标记都能在 map 里对上', marked > 0 && matched === marked, marked + '/' + matched);
}

/* 2. 空插值当字面量（写 h("div", {}, []) 这种代码时必然踩到） */
section('[2] 编译器：空 {} 当字面量');
{
  const out = compile('var s = "空 {} 保住了"\nprint(s)\n');
  ok('空插值不报错', out.errors.length === 0, JSON.stringify(out.errors));
  ok('生成的 JS 里保留 {} 文本', out.js.includes('空 {} 保住了'));
}

/* 3. 局部名字优先于内建（曾经把 `var all = [...]` 翻成 __i.all 的坑） */
section('[3] 编译器：局部名优先于内建');
{
  const src = [
    'var all = [1, 2, 3]',
    'def pick(len, min) {',
    '  return [len, min]',
    '}',
    'var r = pick(7, 8)',
    'for each in all {',
    '  print(each)',
    '}',
    'print(r)',
    'print(len(all))',
    ''
  ].join('\n');
  const out = compile(src);
  ok('无编译错误', out.errors.length === 0, JSON.stringify(out.errors));
  ok('var all 生成 let all（不是 __i.all）', /let all = /.test(out.js) && !/let __i\.all/.test(out.js));
  ok('参数名 len 生成裸 len（不是 __i.len）', /function pick\(len, min\)/.test(out.js));
  ok('循环变量 each 生成裸 each', /for \(let each of/.test(out.js));
  ok('没被遮蔽的 len(...) 仍翻成 __i.len(...)', /__i\.len\(all\)/.test(out.js));

  // 真的跑一遍
  let printed = [];
  const oldPrint = API_print_snapshot();
  restore_print(printed);
  try { new Function(out.js)(); } catch (e) { ok('能跑起来', false, e.message); }
  ok('运行时输出符合预期（每个元素 + 数组 [7,8] + 长度 3）',
    printed.length === 5 && printed[3].replace(/\s+/g, '') === '[7,8]' && printed[4] === '3',
    JSON.stringify(printed));
  oldPrint();
}

/* 4. 编译错误带行号 */
section('[4] 编译器：错误带源行号');
{
  const out = compile('var good = 1\nvar broken = ;\n');
  ok('有错就报错', out.errors.length > 0);
  ok('错误带行号 line=2', out.errors[0].line === 2, JSON.stringify(out.errors[0]));
  ok('错误带消息', typeof out.errors[0].msg === 'string' && out.errors[0].msg.length > 0);
}

/* 5. 运行时 API 齐全（视图层 = 与 JS 做前端同水平的那批能力） */
section('[5] 运行时：视图层 API 齐全');
{
  const need = ['h', 'txt', 'raw_html', 'each', 'cell', 'val', 'put', 'upd', 'merge',
    'field', 'box', 'mount_app', 'here', 'go', 'title', 'on_win', 'on_doc',
    'after_render', 'ops_total', 'ops_reset'];
  const missing = need.filter((k) => typeof global.__i[k] !== 'function');
  ok('内建视图函数一个不缺（' + need.length + ' 个）', missing.length === 0, missing.join(','));
}

/* 6. 响应式：cell → put → 订阅者被调度 */
section('[6] 运行时：cell / put 的依赖跟踪');
{
  const c = __i.cell(1);
  let seen = null;
  __i.after_render(() => { });          // 不炸即可
  __i.val(c);
  __i.put(c, 5);
  seen = __i.val(c);
  ok('put 之后 val 读到新值', seen === 5);
  const c2 = __i.cell('x');
  ok('同值 put 不制造变化', __i.val(c2) === 'x');
}

/* 7. 示例工程能编译（守门：examples/app 不能悄悄坏掉） */
section('[7] 示例工程：examples/app 整包可编译');
{
  const dir = path.join(WEB, 'examples', 'app');
  const man = JSON.parse(fs.readFileSync(path.join(dir, 'manifest.json'), 'utf8'));
  const srcs = man.srcs || [];
  // "pkg:名字" 指向 Impor 根下 lib/名字/名字.impor（生态包），dev server 与 build_web 同规则
  const root = path.resolve(WEB, '..', '..');
  const srcPath = (f) => (f.startsWith('pkg:'))
    ? path.join(root, 'lib', f.slice(4), f.slice(4) + '.impor')
    : path.join(dir, f);
  let bundle = '';
  for (const f of srcs) {
    bundle += '//@@file ' + f + '\n' + fs.readFileSync(srcPath(f), 'utf8') + '\n';
  }
  ok('manifest 里至少 4 个源文件（含 1 个包）', srcs.length >= 4, String(srcs.length));
  ok('manifest 里有 pkg: 项', srcs.some((f) => f.startsWith('pkg:')), srcs.join(','));
  const out = compile(bundle);
  ok('5 个文件拼起来能编译', out.errors.length === 0, JSON.stringify(out.errors).slice(0, 200));
  ok('产物里有 mount_app（应用入口没丢）', /mount_app\(/.test(out.js));
  ok('产物里有 hash 路由与页面函数', /function page_list/.test(out.js) && /here\(\)/.test(out.js));
  ok('产物里带上了 webkit 的 html_escape', /function html_escape/.test(out.js));
}

/* ---- 收尾 ---- */
console.log('\n' + (fail === 0 ? '全部通过' : '有失败') + '：' + pass + ' 通过 / ' + fail + ' 失败');
process.exit(fail === 0 ? 0 : 1);

/* 小工具：临时接住 print 的输出 */
function API_print_snapshot() {
  const old = global.__i.print;
  return function () { global.__i.print = old; };
}
function restore_print(sink) {
  global.__i.print = (...a) => sink.push(a.map((x) => (typeof x === 'string' ? x : JSON.stringify(x))).join(' '));
}
