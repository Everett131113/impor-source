/* 一致性回归：用官方解释器产物（golden.json）比对浏览器端实现
 * 用法：node tools/conformance.js [--verbose]
 */
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');
require(path.join(root, 'js', 'lexer.js'));
require(path.join(root, 'js', 'parser.js'));
require(path.join(root, 'js', 'interp.js'));

const IM = globalThis.Impor;
const casesDir = path.resolve('C:\\Users\\41482\\Desktop\\Impor_Master_Files\\Impor(I++) 3.11.0\\conformance\\cases');
const golden = JSON.parse(fs.readFileSync(path.join(root, 'tools', 'golden.json'), 'utf8'));
const verbose = process.argv.includes('--verbose');

function norm(s) {
  return s.split('\n')
    .filter((l) => !l.startsWith('Impor 提示'))
    .join('\n')
    .replace(/\r/g, '')
    .replace(/^\n+/, '')
    .replace(/\n+$/, '');
}

let pass = 0, fail = 0;
const failures = [];

for (const name of Object.keys(golden).sort()) {
  const file = path.join(casesDir, name);
  if (!fs.existsSync(file)) { console.log('缺文件 ' + name); continue; }
  const src = fs.readFileSync(file, 'utf8');
  let got = '';
  let err = null;
  try {
    const r = IM.runSource(src, { maxMs: 4000 });
    got = r.out;
  } catch (e) {
    err = e;
  }
  const want = norm(golden[name]);
  const actual = norm(got);
  if (!err && actual === want) { pass++; continue; }
  fail++;
  failures.push({ name, want, actual, err });
}

console.log(`通过 ${pass} / ${pass + fail}`);
if (failures.length) {
  console.log('\n失败用例：');
  for (const f of failures) {
    console.log('\n=== ' + f.name);
    if (f.err) console.log('错误: ' + f.err.imporName + ': ' + f.err.message + ' (line ' + (f.err.line || '?') + ')');
    if (verbose || failures.indexOf(f) < 8) {
      console.log('期望: ' + JSON.stringify(f.want));
      console.log('实际: ' + JSON.stringify(f.actual));
    }
  }
}
