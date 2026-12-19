"""最小 Impor 包源服务端（标准库实现，零依赖）。

为什么有这一份：`impor pkg publish` / `install` 认的协议只有两条 ——
  GET <base>/index.json   读全部包版本
  PUT <base>/<file>       写包归档或索引
一个能 GET 静态文件、能 PUT 落盘的 HTTP 服务就是完整的包源。sha256 由客户端算好
写进索引，服务端不碰摘要。

为什么不是 Impor 自己的 std.httpdbin：那份源码在 apps/impor_registry/server.impor，
但当前自举编译器 `mi_mangle_symbols` 在 import 这条大模块链时内存不足（E1013），
编不出 exe（见 docs/包索引.md 的「已知限制」）。这份是过渡实现，等编译器修好可直接换。

用法：
    python tools/registry_server.py --root registry_store --port 18200
    python tools/registry_server.py --root registry_store --port 18200 --token secret

安全边界：
    - 文件名只允许 [A-Za-z0-9._-]，含路径分隔或 .. 直接 400
    - 只接受 .zip / .json
    - 配了 token 就要求 Authorization: Bearer <token>
"""

import argparse
import html
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = ""
TOKEN = ""
LOGFILE = ""
ALLOWED = (".zip", ".json")


def log(msg):
    line = "  %s\n" % msg
    if LOGFILE:
        try:
            with open(LOGFILE, "a", encoding="utf-8") as f:
                f.write(line)
            return
        except Exception:
            pass
    sys.stderr.write(line)


def safe_name(raw):
    if not raw or "/" in raw or "\\" in raw or ".." in raw:
        return None
    if not raw.endswith(ALLOWED):
        return None
    for ch in raw:
        if not (ch.isalnum() or ch in "._-"):
            return None
    return raw


def read_index():
    fp = os.path.join(ROOT, "index.json")
    if not os.path.isfile(fp):
        return {}
    try:
        with open(fp, "r", encoding="utf-8") as f:
            data = json.load(f)
    except Exception:
        return {}
    pk = data.get("packages") if isinstance(data, dict) else None
    return pk if isinstance(pk, dict) else {}


def page():
    pk = read_index()
    rows = []
    total = 0
    for name in sorted(pk):
        entry = pk[name]
        if isinstance(entry, dict):
            vers = sorted(entry.keys(), reverse=True)
            info = entry.get(vers[0]) if vers else {}
            url = (info or {}).get("url", vers[0] + ".zip") if vers else ""
        elif isinstance(entry, list):
            vers = sorted([str(it.get("version", "?")) for it in entry if isinstance(it, dict)], reverse=True)
            url = (entry[0] or {}).get("url", "") if entry else ""
        else:
            vers, url = [], ""
        if not vers:
            continue
        total += len(vers)
        rows.append(
            "<tr><td><b>%s</b></td><td>%s</td><td>%d</td><td><a href=\"/%s\">下载</a></td></tr>"
            % (html.escape(name), html.escape(vers[0]), len(vers), html.escape(url))
        )
    if not rows:
        rows.append('<tr><td colspan="4" class="dim">源里还没有包。用 impor pkg publish 推一个上来。</td></tr>')
    return (
        "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<title>Impor 包源</title><style>"
        "body{margin:0;background:#0b1020;color:#e6edf7;font-family:'Segoe UI',system-ui,sans-serif;padding:40px}"
        "h1{font-size:24px;margin:0 0 6px}p.dim,td.dim{color:#8194b3;font-size:13px}"
        "table{border-collapse:collapse;margin-top:20px;min-width:620px}"
        "th,td{text-align:left;padding:10px 14px;border-bottom:1px solid #1e2a44;font-size:14px}"
        "th{color:#9fb2d4;font-weight:600;font-size:12px;letter-spacing:.04em;text-transform:uppercase}"
        "a{color:#7dd3fc;text-decoration:none}a:hover{text-decoration:underline}"
        "code{background:#131c31;padding:2px 6px;border-radius:4px;font-size:12px}"
        "</style></head><body><h1>Impor 包源</h1>"
        "<p class=\"dim\">%d 个版本 · 协议 <code>GET /index.json</code> + <code>PUT /&lt;file&gt;</code>"
        " · 这个目录整体推到 GitHub Pages 就是公共静态源。</p>"
        "<table><thead><tr><th>包</th><th>最新版本</th><th>版本数</th><th>归档</th></tr></thead><tbody>"
        "%s</tbody></table></body></html>"
    ) % (total, "".join(rows))


class Handler(BaseHTTPRequestHandler):
    server_version = "impor-registry/1.0"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        log("%s - %s" % (self.address_string(), fmt % args))

    def handle_one_request(self):
        try:
            BaseHTTPRequestHandler.handle_one_request(self)
        except Exception as e:
            log("handler 异常: %r" % (e,))
            raise

    def _send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _auth(self):
        if not TOKEN:
            return True
        return self.headers.get("Authorization", "") == "Bearer " + TOKEN

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        path = self.path.split("?")[0]
        if path in ("/", ""):
            return self._send(200, page().encode("utf-8"), "text/html; charset=utf-8")
        if path == "/healthz":
            return self._send(200, b'{"ok":true}', "application/json")
        name = safe_name(path.lstrip("/"))
        if not name:
            return self._send(400, b"bad name", "text/plain; charset=utf-8")
        fp = os.path.join(ROOT, name)
        if not os.path.isfile(fp):
            return self._send(404, ("no such file: " + name).encode("utf-8"), "text/plain; charset=utf-8")
        ctype = "application/json; charset=utf-8" if name.endswith(".json") else "application/zip"
        with open(fp, "rb") as f:
            data = f.read()
        return self._send(200, data, ctype)

    def do_PUT(self):
        if not self._auth():
            return self._send(401, b"need token", "text/plain; charset=utf-8")
        name = safe_name(self.path.split("?")[0].lstrip("/"))
        if not name:
            return self._send(400, b"bad name", "text/plain; charset=utf-8")
        n = int(self.headers.get("Content-Length") or 0)
        data = self.rfile.read(n) if n else b""
        os.makedirs(ROOT, exist_ok=True)
        tmp = os.path.join(ROOT, name + ".part")
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, os.path.join(ROOT, name))
        body = json.dumps({"ok": True, "file": name, "size": len(data)}, ensure_ascii=False).encode("utf-8")
        return self._send(200, body, "application/json; charset=utf-8")


def main(argv=None):
    global ROOT, TOKEN, LOGFILE
    ap = argparse.ArgumentParser(description="最小 Impor 包源（GET 静态 + PUT 落盘）")
    ap.add_argument("--root", default="registry_store", help="包与索引的落盘目录")
    ap.add_argument("--port", type=int, default=18200, help="端口，默认 18200")
    ap.add_argument("--host", default="127.0.0.1", help="监听地址，公网请配 token")
    ap.add_argument("--token", default=os.environ.get("IMPOR_TOKEN", ""), help="PUT 需要的 Bearer 令牌")
    ap.add_argument("--log", default="", help="访问日志文件（默认写 stderr）")
    a = ap.parse_args(argv)
    ROOT = os.path.abspath(a.root)
    TOKEN = a.token
    LOGFILE = a.log
    os.makedirs(ROOT, exist_ok=True)
    srv = ThreadingHTTPServer((a.host, a.port), Handler)
    print("Impor 包源: http://%s:%d/  根目录 %s" % (a.host, a.port, ROOT))
    if not TOKEN:
        print("注意：没配 token，任何能连上这个端口的人都能 PUT。局域网/公网请加 --token。")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n已停机")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
