// run_js.js — 用 Node 跑 imporc.js 编出来的 JS（只用于开发期自测，不是产品依赖）
// 用法：node run_js.js <case.impor> [--emit 输出.js]
const fs = require("fs");
const path = require("path");

const here = __dirname;
require(path.join(here, "..", "rt", "impor_rt.js"));
const { compile } = require(path.join(here, "..", "compiler", "imporc.js"));

const src_path = process.argv[2];
const emitIdx = process.argv.indexOf("--emit");
const src = fs.readFileSync(src_path, "utf8");

const t0 = process.hrtime.bigint();
const r = compile(src);
const t1 = process.hrtime.bigint();

if (r.errors.length) {
  for (const e of r.errors) console.error(`编译错误 第${e.line}行: ${e.msg}`);
  process.exitCode = 1;
}

if (emitIdx > 0) {
  fs.writeFileSync(process.argv[emitIdx + 1], r.js, "utf8");
}

const compileMs = Number(t1 - t0) / 1e6;
if (process.env.IMPOR_SHOW_TIME) console.error(`编译 ${compileMs.toFixed(2)} ms`);

try {
  new Function(r.js)();
} catch (e) {
  console.error("运行出错: " + (e && e.stack ? e.stack : e));
  process.exitCode = 1;
}
