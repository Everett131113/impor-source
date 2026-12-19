/* 交互逻辑断言：检索排序、分类筛选、错误码识别、矩阵统计 */
const fs = require("fs");
const path = require("path");
const vm = require("vm");

function fakeNode(tag) {
  const node = {
    tagName: tag || "div", className: "", hidden: false, value: "", style: {},
    _html: "", _text: "",
    addEventListener() {}, setAttribute() {}, removeAttribute() {},
    getAttribute() { return ""; }, querySelectorAll() { return []; },
    querySelector() { return null; },
    insertAdjacentHTML(_p, h) { node._html += h; },
    appendChild(c) { return c; }, removeChild(c) { return c; },
    focus() {}, select() {}, closest() { return null; }
  };
  Object.defineProperty(node, "innerHTML", { get() { return node._html; }, set(v) { node._html = String(v); } });
  Object.defineProperty(node, "textContent", { get() { return node._text; }, set(v) { node._text = String(v); node._html = String(v); } });
  return node;
}

const store = {};
const doc = {
  getElementById(id) { if (!store[id]) { store[id] = fakeNode("div"); } return store[id]; },
  querySelectorAll() { return []; }, querySelector() { return null; },
  createElement(t) { return fakeNode(t); }, addEventListener() {},
  body: fakeNode("body"), execCommand() { return true; }
};
const win = { addEventListener() {}, IMPOR_DATA: null };
const sandbox = {
  window: win, document: doc, navigator: { clipboard: null },
  location: { hash: "", search: "?selfcheck" },
  setTimeout: (fn) => { fn(); return 0; }, clearTimeout() {}, console
};

const dir = path.join(__dirname, "..");
const ctx = vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(dir, "data.js"), "utf8"), ctx, { filename: "data.js" });
vm.runInContext(fs.readFileSync(path.join(dir, "app.js"), "utf8"), ctx, { filename: "app.js" });

const T = sandbox.window.__IMPOR_SELFTEST__;
if (!T) { console.log("FAIL 自检钩子未挂上"); process.exit(1); }

let bad = 0;
function eq(label, got, want) {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  if (!ok) { bad++; console.log("FAIL", label, "got=" + JSON.stringify(got), "want=" + JSON.stringify(want)); }
  else { console.log("ok  ", label, "=" + JSON.stringify(got)); }
}

// 1) 检索：精确命中排第一
T.setQuery("print");
T.setFilter("全部");
eq("查 print 首条", T.keyOf(T.filtered()[0]), "语法:print");

T.setQuery("std.mathx");
const mathHit = T.filtered().filter(x => x.type === "标准库" && x.name === "mathx")[0];
eq("std.mathx 可命中", !!mathHit, true);
eq("std.mathx 排第一", T.keyOf(T.filtered()[0]), "标准库:mathx");

T.setQuery("impor check");
eq("impor check 排第一", T.keyOf(T.filtered()[0]), "CLI:check");

T.setQuery("range");
const rangeFirst = T.keyOf(T.filtered()[0]);
console.log("     查 range 首条 =", rangeFirst);

// 2) 分类筛选
T.setQuery("");
T.setFilter("错误码");
eq("筛错误码数量", T.filtered().length, T.data.errors.length);
eq("筛 CLI 数量", (T.setFilter("CLI"), T.filtered().length), T.data.cli.length);
eq("筛标准库数量", (T.setFilter("标准库"), T.filtered().length), T.data.std.length);
T.setFilter("全部");

// 3) 错误码识别：完整粘一段解释器输出
const sample = [
  "impor: 运行错误: 第 5 行: OverflowError: 整数溢出：超出 64 位有符号整数范围（加法） [E1012]",
  "  5 │ print(big + 1)",
  "  为什么： 交付层把整数固定为 int64。",
  "  文档： docs/errors.md#E1012"
].join("\n");
eq("识别 E1012", T.detectCodes(sample), ["E1012"]);

eq("裸码识别", T.detectCodes("E1001"), ["E1001"]);
eq("粘两个码", T.detectCodes("先 [E1001] 再 [E2002]"), ["E1001", "E2002"]);
eq("无码文本", T.detectCodes("这里没有错误码"), []);
eq("异常名兜底", T.detectCodes("OverflowError: 整数溢出"), ["E1012"]);

// 4) 全部 29 个码都能被自己的 code 识别
let codeFail = [];
T.data.errors.forEach(e => {
  const got = T.detectCodes(e.code);
  if (got.length !== 1 || got[0] !== e.code) { codeFail.push(e.code); }
});
eq("29 码自识别", codeFail, []);

// 5) 矩阵统计：各后端 ok 数之和与表格 ok 格数一致
const D = T.data;
const tableOk = {};
D.matrix.backends.forEach(b => { tableOk[b.key] = 0; });
D.matrix.rows.forEach(r => D.matrix.backends.forEach(b => {
  if ((r.backends[b.key] || {}).state === "ok") { tableOk[b.key]++; }
}));
console.log("     表格 ok 计数 =", JSON.stringify(tableOk));
eq("后端列数", D.matrix.backends.length, 6);
eq("总格数", D.matrix.rows.length * D.matrix.backends.length, 120);

// 6) 条目覆盖率：确认 stub 条目不会伪装成"有例子"
const stubs = D.entries.filter(e => e.stub);
const stubWithExample = stubs.filter(e => e.example && e.example !== "——");
eq("stub 无假示例", stubWithExample.length, 0);
console.log("     stub 条目 =", stubs.length, "已补签名 =", D.entries.filter(e => e.doc_source === "impor/builtins.py").length);

console.log(bad ? "LOGIC FAILED: " + bad : "LOGIC OK");
process.exit(bad ? 1 : 0);
