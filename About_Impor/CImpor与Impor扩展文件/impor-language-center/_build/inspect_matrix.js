const fs = require("fs");
const path = require("path");
const s = fs.readFileSync(path.join(__dirname, "..", "data.js"), "utf8");
const D = JSON.parse(s.slice(s.indexOf("{"), s.lastIndexOf("}") + 1).replace(/;\s*$/, ""));

let shown = 0;
D.matrix.rows.forEach(r => {
  D.matrix.backends.forEach(b => {
    const c = r.backends[b.key];
    if (c && c.state !== "ok" && !c.reason && shown < 6) {
      shown++;
      console.log("[gap]", r.feature, "|", b.key, "|", c.state, "| note =", JSON.stringify(c.note));
    }
  });
});

console.log("\n--- coverage ---");
console.log(JSON.stringify(D.matrix.coverage));

console.log("\n--- violations ---");
console.log(JSON.stringify(D.matrix.violations, null, 1));

console.log("\n--- backends ---");
console.log(JSON.stringify(D.matrix.backends));

console.log("\n--- caps sample ---");
console.log(JSON.stringify(D.caps.cases[0]));
