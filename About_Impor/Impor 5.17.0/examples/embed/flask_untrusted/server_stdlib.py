"""同一个演示的零依赖版本（只用标准库），用来在本机当场验证。

和 app.py 一模一样的三个场景：
    POST /judge        正常判定
    POST /judge        类型错误 → 422 + 四段式错误契约
    POST /run/spin     死循环    → 408 + TIMEOUT

另外 GET / 是一个页面，把错误契约直接渲染成人话 —— 这正是宿主省下来的客服成本。

跑法：
    python server_stdlib.py
    curl -X POST --data-binary "A100,2,99.5" http://127.0.0.1:8000/judge
"""

from __future__ import annotations

import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(_HERE, "..", "..", "..", "hosts", "python"))

from impor_embed import ImporError, ImporVM  # noqa: E402

RULE = os.path.join(_HERE, "rule.impor")
BLACKLIST = {"A999", "A666"}

vm = ImporVM(budget_ms=50)
vm.on_host_call(lambda name, arg: "yes" if name == "blacklist" and arg in BLACKLIST else "no")
vm.load_file(RULE)
vm.run()

PAGE = """<!doctype html><meta charset="utf-8"><title>Impor 宿主嵌入演示</title>
<style>body{font:16px/1.7 system-ui,"Segoe UI",sans-serif;max-width:760px;margin:6vh auto;padding:0 24px;background:#0f1116;color:#e6e8ee}
code{background:#1b1f27;padding:2px 6px;border-radius:4px}
.err{border-left:3px solid #e05656;padding:12px 16px;background:#1a1416;border-radius:0 8px 8px 0;margin:16px 0}
.ok{border-left:3px solid #3fb27f;padding:12px 16px;background:#121a16;border-radius:0 8px 8px 0}
h1{font-size:24px}dt{color:#8b93a7;font-size:13px;margin-top:8px}</style>
<h1>不可信逻辑，交给 Impor 跑</h1>
<p>这个页面本身就是宿主。<code>rule.impor</code> 由模型生成 / 用户提交，
宿主只信它返回的字符串，和它失败时的四个字段。</p>
<p>试试：</p>
<pre>curl -X POST --data-binary "A100,2,99.5" http://127.0.0.1:8000/judge
curl -X POST --data-binary "A100,abc,1"   http://127.0.0.1:8000/judge
curl -X POST --data-binary ""             http://127.0.0.1:8000/run/spin</pre>
<div class="ok"><b>正常</b>：<code>{"ok":true,"result":"PASS 199.0"}</code></div>
<div class="err"><b>类型错（422）</b>：code=ValueError / why=为什么错 / fix=怎么改 / docs=文档在哪<br>
—— 这四段不是宿主拼的，是 Impor 运行时自带的。</div>
<div class="err"><b>死循环（408）</b>：50 ms 预算用完，VM 在指令边界上停住，宿主拿到 TIMEOUT 而不是挂死。</div>
"""


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _send(self, code: int, payload: dict) -> None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:  # noqa: N802
        body = PAGE.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self) -> None:  # noqa: N802
        n = int(self.headers.get("Content-Length") or 0)
        data = self.rfile.read(n).decode("utf-8", "replace").strip()
        path = self.path.strip("/")
        fn = path.split("/", 1)[1] if path.startswith("run/") else "judge"
        try:
            out = vm.call(fn, data)
            self._send(200, {"ok": True, "result": out, "instructions": vm.instructions})
        except ImporError as ex:
            payload = ex.as_dict()
            payload["instructions"] = vm.instructions
            self._send(408 if ex.status == -5 else 422, payload)

    def log_message(self, fmt: str, *args) -> None:  # 安静一点
        pass


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    print(f"impor embed demo on http://127.0.0.1:{port}  (version {vm.version})")
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
