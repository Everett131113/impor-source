const fs = require('fs');
const path = require('path');
const root = path.resolve(__dirname, '..');
require(path.join(root, 'js', 'lexer.js'));
require(path.join(root, 'js', 'parser.js'));
require(path.join(root, 'js', 'interp.js'));
const IM = globalThis.Impor;
const code = fs.readFileSync(path.join(__dirname, 'dbg.impor'), 'utf8');
try {
  const r = IM.runSource(code);
  console.log('OUT:', JSON.stringify(r.out));
} catch (e) {
  console.log(e.imporName + ': ' + e.message);
  if (e.stack) console.log(e.stack);
  try {
    const ast = IM.parse(code);
    console.log(JSON.stringify(ast.body[4] || ast.body, null, 1).slice(0, 800));
  } catch (p) { console.log('parse err', p.message); }
}
