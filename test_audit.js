// test_audit.js —— 审计层冒烟测试（Node）
// 用法： node test_audit.js
const path = require('path');
const audit = require(path.join(__dirname, 'playground', 'audit.js'));

const cases = [
  ['拼错名字（静态）', `
var count = 3
print(cuont)
`, ['UNRESOLVED_NAME']],

  ['参数个数不对', `
def area(w, h)
    return w * h
print(area(4))
`, ['ARITY']],

  ['除零', `
var n = 10
var d = 0
print(n / d)
`, ['DIV_ZERO']],

  ['下标越界', `
var xs = [1, 2, 3]
print(xs[3])
`, ['INDEX_RANGE']],

  ['死循环', `
var i = 0
while true
    i = i + 1
`, ['WHILE_TRUE', 'INFINITE_LOOP']],

  ['干净代码', `
def fib(n)
    if n < 2
        return n
    return fib(n - 1) + fib(n - 2)
print(fib(10))
`, []]
];

let fail = 0;
for (const [name, src, expectCodes] of cases) {
  const r = audit.analyze(src);
  const codes = r.diagnostics.map(d => d.code);
  const hit = expectCodes.every(c => codes.includes(c));
  const clean = expectCodes.length === 0 ? (r.ok && codes.length === 0) : true;
  const pass = hit && clean;
  if (!pass) fail++;
  console.log(`${pass ? 'PASS' : 'FAIL'}  ${name}`);
  console.log(`      ok=${r.ok} output=${JSON.stringify(r.output)} codes=[${codes.join(',')}]`);
  if (!pass) console.log('      ' + JSON.stringify(r.diagnostics, null, 2));
  const first = r.diagnostics.find(d => d.level === 'error') || r.diagnostics[0];
  if (first) console.log(`      → 第${first.line}行 ${first.code}：${first.message}`);
}
console.log(`\n${cases.length - fail}/${cases.length} 通过`);
process.exit(fail ? 1 : 0);
