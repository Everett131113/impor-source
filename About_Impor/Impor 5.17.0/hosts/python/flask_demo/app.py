"""Flask 宿主演示：主程序不改，只把「不可信逻辑」下沉给 Impor 执行。

跑法:
    cd hosts\\python\\flask_demo
    python app.py            # 默认 http://127.0.0.1:18300

三条路由:
    GET  /              演示页（两个按钮：正常规则 / 故障规则）
    POST /api/execute   {"fn":"grade","args":["1999"]} -> {"ok":true,"result":"P1"}
                        {"fn":"boom"}                 -> 400 + 四段式错误契约

为什么这不是玩具:
    * 判定逻辑在 rules/grade.impor，改规则不碰 Python 一行；
    * 出错的返回体是固定字段（code/why/fix/docs/line），前端不用解析栈；
    * 执行预算 2000ms，超了 VM 会被打断（IMPOR_EMBED 的沙箱能力）。

并发注意: VM 是进程单例且非线程安全，这里用全局锁串行化。
真要高并发，一个线程一个进程，或换子进程后端。
"""
import os
import sys
import threading

from flask import Flask, jsonify, request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))          # hosts/python → impor_embed.py
from impor_embed import ImporError, ImporVM        # noqa: E402

RULE_PATH = os.path.join(HERE, "rules", "grade.impor")
PORT = int(os.environ.get("PORT", "18300"))

app = Flask(__name__)
_lock = threading.Lock()
_vm = None


def get_vm() -> ImporVM:
    """懒加载：一个进程一个 VM，规则读一次编译一次。"""
    global _vm
    if _vm is None:
        src = open(RULE_PATH, encoding="utf-8").read()
        vm = ImporVM(budget_ms=2000)
        vm.load_source(src, "grade.impor")
        vm.run()
        _vm = vm
    return _vm


@app.get("/")
def index():
    return INDEX_HTML


@app.post("/api/execute")
def execute():
    body = request.get_json(force=True, silent=True) or {}
    fn = str(body.get("fn") or "grade")
    args = body.get("args") or []
    if not isinstance(args, list):
        return jsonify({"ok": False, "message": "args 必须是数组"}), 400
    with _lock:
        try:
            out = get_vm().call(fn, *[str(a) for a in args])
        except ImporError as e:
            # 关键：四段式错误直接变成字段，宿主原样返回给前端
            return jsonify(e.as_dict()), 400
    return jsonify({"ok": True, "result": out})


INDEX_HTML = """<!doctype html>
<meta charset="utf-8">
<title>Impor 嵌入演示 · 工单分级</title>
<style>
 body{font:15px/1.6 system-ui,"Segoe UI",sans-serif;max-width:760px;margin:40px auto;padding:0 16px;color:#1b1f24}
 h1{font-size:20px;margin:0 0 4px}
 p.sub{color:#667;margin:0 0 20px}
 button{font:inherit;padding:8px 14px;margin-right:8px;border:1px solid #c7ccd1;border-radius:8px;background:#f7f8fa;cursor:pointer}
 button:hover{background:#eef1f4}
 pre{background:#0f1419;color:#d7e0e8;padding:14px;border-radius:10px;overflow:auto;font-size:13px}
 .err{border-left:4px solid #d4364a;background:#fff5f6;padding:12px 14px;border-radius:8px;margin-top:14px}
 .err b{color:#a5132a}
 .row{margin:10px 0}
 code{background:#eef1f4;padding:1px 5px;border-radius:4px}
</style>
<h1>Impor 嵌入演示 · 工单分级</h1>
<p class="sub">规则在 <code>rules/grade.impor</code>，Flask 主程序不改，只负责把请求交给 Impor 并渲染结果。</p>
<div class="row">
  <button onclick="run('grade',['1999'])">正常规则：金额 1999 → P1</button>
  <button onclick="run('boom',[])">故障规则：除零 → 错误契约</button>
</div>
<pre id="out">点上面任一按钮</pre>
<div id="err"></div>
<script>
async function run(fn, args){
  const r = await fetch('/api/execute',{method:'POST',headers:{'content-type':'application/json'},
    body:JSON.stringify({fn:fn,args:args})});
  const j = await r.json();
  document.getElementById('out').textContent = JSON.stringify(j,null,2);
  const box = document.getElementById('err');
  if(j.ok){ box.innerHTML=''; return; }
  box.innerHTML = '<div class="err"><b>'+ (j.code||j.kind||'错误') +'</b> 第'+j.line+'行 · '+
    (j.message||'') + '<br>为什么：'+(j.why||'-') + '<br>怎么改：'+(j.fix||'-') +
    '<br>文档：'+(j.docs||'-') + '</div>';
}
</script>
"""

if __name__ == "__main__":
    app.run(host="127.0.0.1", port=PORT, threaded=True)
