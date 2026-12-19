// 对拍：playground/impor.js 的输出 vs 官方原生实现的输出
const fs = require('fs');
const path = require('path');
const { run } = require(path.join(__dirname, 'playground', 'impor.js'));

const demoDir = path.join(__dirname, 'playground', 'demos');
const goldDir = process.argv[2];
if (!goldDir) { console.error('用法: node check_playground.js <golden目录>'); process.exit(2); }

let pass = 0, fail = 0;
for (const f of fs.readdirSync(demoDir).filter((n) => n.endsWith('.impor'))) {
  const name = f.replace(/\.impor$/, '');
  const src = fs.readFileSync(path.join(demoDir, f), 'utf8');
  const want = fs.readFileSync(path.join(goldDir, name + '.txt'), 'utf8').replace(/\r\n/g, '\n').trimEnd();
  const got = run(src);
  const actual = (got.output || '').trimEnd();
  const ok = !got.error && actual === want;
  if (ok) { pass++; console.log('PASS ' + name); }
  else {
    fail++;
    console.log('FAIL ' + name);
    if (got.error) console.log('  error: line ' + got.error.line + ' ' + got.error.message);
    else {
      const a = actual.split('\n'), w = want.split('\n');
      for (let i = 0; i < Math.max(a.length, w.length); i++) {
        if (a[i] !== w[i]) { console.log('  第 ' + (i + 1) + ' 行: 期望 [' + (w[i] ?? '<无>') + '] 实际 [' + (a[i] ?? '<无>') + ']'); break; }
      }
    }
  }
}
console.log(`\n${pass}/${pass + fail} 通过`);
process.exit(fail ? 1 : 0);
