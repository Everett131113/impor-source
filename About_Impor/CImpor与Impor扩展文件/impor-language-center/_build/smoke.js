/* 启动逻辑冒烟测试：最小 DOM 桩，只求不抛异常、关键渲染函数能产出字符串 */
const fs = require("fs");
const path = require("path");
const vm = require("vm");

function fakeNode(tag) {
  const node = {
    tagName: tag || "div",
    className: "",
    hidden: false,
    textContent: "",
    value: "",
    style: {},
    _html: "",
    _text: "",
    addEventListener() {},
    setAttribute() {},
    removeAttribute() {},
    getAttribute() { return ""; },
    querySelectorAll() { return []; },
    querySelector() { return null; },
    insertAdjacentHTML(_pos, html) { node._html += html; },
    appendChild(c) { return c; },
    removeChild(c) { return c; },
    focus() {},
    select() {},
    closest() { return null; }
  };
  Object.defineProperty(node, "innerHTML", {
    get() { return node._html; },
    set(v) { node._html = String(v); }
  });
  Object.defineProperty(node, "textContent", {
    get() { return node._text; },
    set(v) { node._text = String(v); node._html = String(v); }
  });
  return node;
}

const store = {};
const doc = {
  getElementById(id) {
    if (!store[id]) { store[id] = fakeNode("div"); }
    return store[id];
  },
  querySelectorAll() { return []; },
  querySelector() { return null; },
  createElement(tag) { return fakeNode(tag); },
  addEventListener() {},
  body: fakeNode("body"),
  execCommand() { return true; }
};

const win = {
  addEventListener() {},
  IMPOR_DATA: null
};

const sandbox = {
  window: win,
  document: doc,
  navigator: { clipboard: null },
  location: { hash: "" },
  setTimeout: (fn) => { try { fn(); } catch (e) { throw e; } return 0; },
  clearTimeout() {},
  console
};

const dataSrc = fs.readFileSync(path.join(__dirname, "..", "data.js"), "utf8");
const appSrc = fs.readFileSync(path.join(__dirname, "..", "app.js"), "utf8");

const ctx = vm.createContext(sandbox);
vm.runInContext(dataSrc, ctx, { filename: "data.js" });
vm.runInContext(appSrc, ctx, { filename: "app.js" });

// 关键渲染产物健康检查
const checks = [
  ["topLamps", "lamp-group"],
  ["railStats", "stat"],
  ["typeChips", "chip"],
  ["codesIndex", "code-row"],
  ["hitList", "hit"],
  ["detail", "paper-pins"],
  ["footStamp", "IMPOR"]
];

let bad = 0;
for (const [id, needle] of checks) {
  const html = store[id] ? String(store[id]._html) : "";
  const ok = html.includes(needle) && !html.includes("undefined") && !html.includes("[object");
  if (!ok) {
    bad++;
    console.log("FAIL", id, "len=" + html.length, "sample=" + html.slice(0, 120));
  } else {
    console.log("ok  ", id, "len=" + html.length);
  }
}

// 数据完整性：矩阵每行六个后端、错误码字段齐全、条目数对得上
const D = sandbox.window.IMPOR_DATA;
const dchecks = [];
dchecks.push(["矩阵行", D.matrix.rows.length, 20]);
dchecks.push(["矩阵后端列", D.matrix.backends.length, 6]);
dchecks.push(["实测用例", D.caps.cases.length, 11]);
dchecks.push(["语法条目", D.entries.length, 196]);
dchecks.push(["错误码", D.errors.length, 29]);
dchecks.push(["标准库", D.std.length, 37]);
dchecks.push(["CLI", D.cli.length, 37]);

D.matrix.rows.forEach((r, i) => {
  D.matrix.backends.forEach((b) => {
    if (!r.backends[b.key]) { dchecks.push(["缺格 " + i + "/" + b.key, 0, 1]); }
  });
});
D.errors.forEach((e) => {
  if (!e.title || !e.why || !e.fix) { dchecks.push(["字段缺失 " + e.code, 0, 1]); }
});

dchecks.forEach(([label, got, want]) => {
  if (got !== want) { bad++; console.log("DATA FAIL", label, "got=" + got, "want=" + want); }
  else { console.log("ok  ", label, "=", got); }
});

console.log(bad ? "SMOKE FAILED: " + bad : "SMOKE OK");
process.exit(bad ? 1 : 0);
