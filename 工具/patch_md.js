const fs = require('fs');
const path = require('path');

// 自动查找 VS Code 安装目录下的 markdown 语法文件
function findGrammar() {
  const roots = [
    path.join(process.env.LOCALAPPDATA || '', 'Programs', 'Microsoft VS Code'),
    'C:\\Program Files\\Microsoft VS Code',
    'C:\\Program Files (x86)\\Microsoft VS Code'
  ];
  for (const root of roots) {
    if (!fs.existsSync(root)) continue;
    const subs = [root];
    try {
      for (const n of fs.readdirSync(root)) {
        const p = path.join(root, n);
        try { if (fs.statSync(p).isDirectory()) subs.push(p); } catch (e) {}
      }
    } catch (e) {}
    for (const s of subs) {
      const p = path.join(s, 'resources', 'app', 'extensions', 'markdown-basics', 'syntaxes', 'markdown.tmLanguage.json');
      if (fs.existsSync(p)) return p;
    }
  }
  return null;
}

const file = findGrammar();
if (!file) {
  console.log('没找到 VS Code 的 markdown 语法文件。');
  console.log('可能 VS Code 没装，或者装在别的位置。');
  process.exit(1);
}
console.log('语法文件: ' + file);

const j = JSON.parse(fs.readFileSync(file, 'utf8'));
if (j.repository && j.repository.fenced_code_block_impor) {
  console.log('已经打过补丁，不需要重复操作。');
  process.exit(0);
}

const backup = file + '.impor-bak';
if (!fs.existsSync(backup)) {
  fs.copyFileSync(file, backup);
  console.log('已备份原文件: ' + backup);
}

j.repository.fenced_code_block_impor = {
  begin: "(^|\\G)(\\s*)(`{3,}|~{3,})\\s*(impor|I\\+\\+|i\\+\\+)\\s*$",
  beginCaptures: {
    "3": { name: "punctuation.definition.markdown" },
    "4": { name: "fenced_code.block.language" }
  },
  end: "(^|\\G)(\\2|\\s{0,3})(\\3)\\s*$",
  endCaptures: { "3": { name: "punctuation.definition.markdown" } },
  name: "markup.fenced_code.block.markdown",
  contentName: "meta.embedded.block.impor",
  patterns: [{ include: "source.impor" }]
};
j.repository.fenced_code_block.patterns.unshift({ include: "#fenced_code_block_impor" });

fs.writeFileSync(file, JSON.stringify(j, null, 2), 'utf8');
console.log('补丁已写入。现在重启 VS Code，md 里的 ```impor 代码块就会上色。');
console.log('（前提：vscode-impor 扩展已安装，它提供 source.impor 语法）');