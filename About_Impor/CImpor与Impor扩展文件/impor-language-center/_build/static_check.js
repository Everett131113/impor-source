/* 静态自检：类名齐备、无外链素材、本地文件引用完整 */
const fs = require("fs");
const path = require("path");
const dir = path.join(__dirname, "..");

const css = fs.readFileSync(path.join(dir, "styles.css"), "utf8");
const app = fs.readFileSync(path.join(dir, "app.js"), "utf8");
const html = fs.readFileSync(path.join(dir, "index.html"), "utf8");

let bad = 0;

// 1) 从 JS 与 HTML 里收集 class="..." 的每个 token
const used = new Set();
const re = /class="([^"]*)"/g;
let m;
while ((m = re.exec(app + "\n" + html)) !== null) {
  m[1].split(/\s+/).forEach(t => {
    if (!t || t.indexOf("${") >= 0) { return; }
    used.add(t.replace(/[^\w-]/g, ""));
  });
}
const missing = [];
const dynamic = new Set(["cls"]); // JS 里拼出来的变量名，不是真实类名
used.forEach(t => {
  if (!t || dynamic.has(t)) { return; }
  if (!new RegExp("\\." + t + "\\b").test(css)) { missing.push(t); }
});
if (missing.length) { bad++; console.log("FAIL 样式缺类:", missing.join(", ")); }
else { console.log("ok  样式覆盖全部类名，共", used.size, "个"); }

// 2) 外链：只允许字体镜像
const urls = (html + css + app).match(/https?:\/\/[^\s"'<>)]+/g) || [];
const outside = urls.filter(u => !u.startsWith("https://miaoda.feishu.cn/fonts/"));
if (outside.length) { bad++; console.log("FAIL 非白名单外链:", outside.join("\n")); }
else { console.log("ok  外链仅字体镜像:", urls.length, "条"); }

// 3) 本地引用
["styles.css", "app.js", "data.js"].forEach(f => {
  const exists = fs.existsSync(path.join(dir, f));
  const linked = html.includes(f);
  if (!exists || !linked) { bad++; console.log("FAIL 引用", f, "exists=" + exists, "linked=" + linked); }
  else { console.log("ok  引用", f); }
});

// 4) 禁项
const forbidden = [
  ['type="module"', /type="module"/],
  ["http 图片", /<img[^>]+src="https?:/],
  ["CDN 脚本", /<script[^>]+src="https?:/],
  ["平台 CDN 素材", /(bytedance|byteimg|lf-\d)/i]
];
forbidden.forEach(([label, rx]) => {
  if (rx.test(html + css + app)) { bad++; console.log("FAIL 命中禁项:", label); }
  else { console.log("ok  无", label); }
});

// 5) 编码：中文能正常读出、无替换字符
["index.html", "app.js", "data.js", "styles.css"].forEach(f => {
  const t = fs.readFileSync(path.join(dir, f), "utf8");
  if (t.includes("\uFFFD")) { bad++; console.log("FAIL", f, "存在替换字符"); }
});
console.log("ok  四个文件无编码损坏");

console.log(bad ? "STATIC FAILED: " + bad : "STATIC OK");
process.exit(bad ? 1 : 0);
