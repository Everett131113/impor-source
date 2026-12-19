// Impor (I++) VS Code 扩展客户端（纯 JS，无需 TypeScript 编译）
//
// v5.17.12 起：语言服务器改为**原生 exe**（tools/impor_lsp.exe），不再需要 Python。
// 查找顺序：impor.serverPath 配置 → 扩展目录旁的 tools/impor_lsp.exe → PATH → 回退 Python。
// 格式化走 LSP textDocument/formatting，运行脚本走原生 CLI `impor run`。
'use strict';

const vscode = require('vscode');
const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');

// 语言客户端是可选依赖：没装 node_modules 时，语法高亮与原生调试仍然可用
let LanguageClient = null;
let TransportKind = null;
try {
  const lc = require('vscode-languageclient/node');
  LanguageClient = lc.LanguageClient;
  TransportKind = lc.TransportKind;
} catch (e) {
  LanguageClient = null;
}

let client = null;
let outputChannel = null;

function cfg() {
  return vscode.workspace.getConfiguration('impor');
}

function pythonExec() {
  return cfg().get('pythonPath', 'python');
}

function cliExec() {
  return cfg().get('cliPath', 'impor');
}

// 在打开的工作区里找 tools/<name>（用户在自己的 Impor 项目里工作时最常用）
function workspaceTool(name) {
  const folders = vscode.workspace.workspaceFolders || [];
  for (const f of folders) {
    if (f.uri.scheme !== 'file') continue;
    const p = path.join(f.uri.fsPath, 'tools', name);
    try {
      if (fs.existsSync(p)) return p;
    } catch (e) { /* 忽略 */ }
  }
  return null;
}

// 解析语言服务器：优先原生 exe，实在找不到才回退 Python
function resolveServer() {
  const explicit = String(cfg().get('serverPath', '') || '').trim();
  if (explicit) {
    return { cmd: explicit, args: [], native: true };
  }
  // 三种布局：打包自带的 bin/、开发态扩展旁 tools/、仓库根 tools/
  const candidates = [
    path.join(__dirname, '..', 'bin', 'impor_lsp.exe'),
    path.join(__dirname, '..', 'tools', 'impor_lsp.exe'),
    path.join(__dirname, '..', '..', 'tools', 'impor_lsp.exe')
  ];
  for (const c of candidates) {
    try {
      if (fs.existsSync(c)) return { cmd: c, args: [], native: true };
    } catch (e) { /* 忽略 */ }
  }
  const ws = workspaceTool('impor_lsp.exe');
  if (ws) return { cmd: ws, args: [], native: true };
  // 装成 vsix、exe 都不在身边时，退到 PATH 里的 impor_lsp.exe
  return { cmd: 'impor_lsp.exe', args: [], native: true };
}

// 解析调试适配器：优先原生 tools/impor_dap.exe，找不到才回退 Python
function resolveDap() {
  const explicit = String(cfg().get('dapPath', '') || '').trim();
  if (explicit) return explicit;
  const candidates = [
    path.join(__dirname, '..', 'bin', 'impor_dap.exe'),
    path.join(__dirname, '..', 'tools', 'impor_dap.exe'),
    path.join(__dirname, '..', '..', 'tools', 'impor_dap.exe')
  ];
  for (const c of candidates) {
    try {
      if (fs.existsSync(c)) return c;
    } catch (e) { /* 忽略 */ }
  }
  return workspaceTool('impor_dap.exe');
}

function activate(context) {
  outputChannel = vscode.window.createOutputChannel('Impor Language Server');
  context.subscriptions.push(outputChannel);

  // DAP：原生适配器（tools/impor_dap.exe），不可用时回退 python -m impor dap
  try {
    if (vscode.debug && vscode.debug.registerDebugAdapterDescriptorFactory) {
      context.subscriptions.push(vscode.debug.registerDebugAdapterDescriptorFactory('impor', {
        createDebugAdapterDescriptor() {
          const native = resolveDap();
          if (native) {
            outputChannel.appendLine(`[dap] 原生调试适配器: ${native}`);
            return new vscode.DebugAdapterExecutable(native, []);
          }
          outputChannel.appendLine('[dap] 未找到 tools/impor_dap.exe，回退 Python');
          return new vscode.DebugAdapterExecutable(pythonExec(), ['-m', 'impor', 'dap']);
        }
      }));
    }
  } catch (err) {
    outputChannel.appendLine(`[dap] ${err && err.message ? err.message : err}`);
  }

  const serverOptions = () => {
    return new Promise((resolve, reject) => {
      const srv = resolveServer();
      outputChannel.appendLine(`[lsp] 启动: ${srv.cmd}`);

      const child = spawn(srv.cmd, srv.args, {
        stdio: ['pipe', 'pipe', 'pipe']
      });

      child.on('error', (err) => {
        outputChannel.appendLine(`[lsp] 原生服务器启动失败: ${err.message}，回退 Python`);
        // 回退：python -m impor lsp
        const py = pythonExec();
        const fb = spawn(py, ['-m', 'impor', 'lsp'], { stdio: ['pipe', 'pipe', 'pipe'] });
        fb.on('error', (e2) => {
          vscode.window.showErrorMessage(
            `Impor LSP 启动失败：${e2.message}\n` +
            '请确认 tools/impor_lsp.exe 存在，或在设置里指定 impor.serverPath'
          );
          reject(e2);
        });
        fb.stderr.on('data', (d) => outputChannel.appendLine(`[stderr] ${d.toString().trimEnd()}`));
        resolve({ reader: fb.stdout, writer: fb.stdin });
      });

      // 必须消费 stderr：否则管道写满后服务会阻塞
      child.stderr.on('data', (data) => {
        outputChannel.appendLine(`[stderr] ${data.toString().trimEnd()}`);
      });
      child.on('exit', (code, signal) => {
        if (code !== 0 && code !== null) {
          outputChannel.appendLine(`[exit] code=${code} signal=${signal || ''}`);
        }
      });
      resolve({ reader: child.stdout, writer: child.stdin });
    });
  };

  const clientOptions = {
    documentSelector: [{ language: 'impor', scheme: 'file' }],
    synchronize: { configurationSection: 'impor' },
    outputChannel
  };

  if (!LanguageClient) {
    outputChannel.appendLine('[lsp] 未安装 vscode-languageclient：语法高亮与调试可用，LSP 功能跳过');
  } else {
    client = new LanguageClient('impor-lsp', 'Impor (I++) Language Server',
      serverOptions, clientOptions);
    client.start().catch((err) => {
      outputChannel.appendLine(`[start] ${err && err.message ? err.message : err}`);
    });
  }

  // 运行当前脚本：走原生 CLI，不再经过 Python
  context.subscriptions.push(vscode.commands.registerCommand('impor.runFile', async () => {
    const ed = vscode.window.activeTextEditor;
    if (!ed) return;
    const f = ed.document.fileName;
    const term = vscode.window.createTerminal('Impor');
    term.sendText(`${cliExec()} run "${f}"`);
    term.show();
  }));

  // 格式化当前脚本：走 LSP，与 `impor fmt` 同一套风格
  context.subscriptions.push(vscode.commands.registerCommand('impor.formatFile', async () => {
    const ed = vscode.window.activeTextEditor;
    if (!ed) return;
    try {
      await vscode.commands.executeCommand('editor.action.formatDocument');
      vscode.window.showInformationMessage('Impor 已格式化');
    } catch (err) {
      vscode.window.showErrorMessage(`格式化失败: ${err && err.message ? err.message : err}`);
    }
  }));

  // CodeLens：点击“N 处引用”跳到引用列表
  context.subscriptions.push(vscode.commands.registerCommand('impor.showReferences', async (uri, line, character) => {
    try {
      const doc = await vscode.workspace.openTextDocument(vscode.Uri.parse(uri));
      const pos = new vscode.Position(line, character);
      const locations = await vscode.commands.executeCommand(
        'vscode.executeReferenceProvider', doc.uri, pos);
      await vscode.commands.executeCommand('editor.action.showReferences', doc.uri, pos, locations || []);
    } catch (err) {
      vscode.window.showErrorMessage(`查询引用失败: ${err && err.message ? err.message : err}`);
    }
  }));
}

function deactivate() {
  if (client) {
    return client.stop();
  }
}

module.exports = { activate, deactivate };