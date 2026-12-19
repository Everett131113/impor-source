"""把「不可信订单判定逻辑」下沉给 Impor —— Flask 生产形态。

主程序（这个文件）是可信的：它持有 Flask、持有黑名单数据库连接；
判单逻辑是不可信的：它可能由模型生成、或用户提交，跑在 Impor 里。

关键点是**没有**发生的事情：
    * 没有 import 任何 Impor-Python 桥、没有子进程、没有把脚本转成 Python；
    * 没有把黑名单连接交给脚本，只开了一个 host_call("blacklist", sku)；
    * 脚本写错时，宿主不需要 except 一堆栈，直接拿 code/why/fix/docs 渲染。

跑法：
    pip install flask
    python app.py
    curl -X POST --data-binary "A100,2,99.5" http://127.0.0.1:8000/judge

零依赖版本见同目录 server_stdlib.py（只用标准库，用来在本机实测）。
"""

from __future__ import annotations

import os
import sys

import flask

# hosts/python 不是包，直接加路径；生产里 pip install 后就不需要这两行
_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(_HERE, "..", "..", "..", "hosts", "python"))

from impor_embed import ImporError, ImporVM  # noqa: E402

RULE = os.path.join(_HERE, "rule.impor")
BLACKLIST = {"A999", "A666"}          # 真实场景换成数据库

app = flask.Flask(__name__)

# 一个进程一个 VM：VM 是进程单例，部署时别开多线程跑同一个实例。
# 要并发就 fork 多进程，每个进程自己 new 一个。
vm = ImporVM(budget_ms=50)            # 50 ms 预算：判一行不需要更多
vm.on_host_call(lambda name, arg: "yes" if name == "blacklist" and arg in BLACKLIST else "no")
vm.load_file(RULE)
vm.run()


@app.post("/judge")
def judge():
    line = flask.request.get_data(as_text=True).strip()
    try:
        result = vm.call("judge", line)
        return flask.jsonify({"ok": True, "result": result,
                              "instructions": vm.instructions})
    except ImporError as ex:
        # 错误契约原样给前端：它自己知道该展示哪几段
        payload = ex.as_dict()
        payload["instructions"] = vm.instructions
        return flask.jsonify(payload), 422


@app.post("/run/<fn>")
def run_any(fn: str):
    """演示预算：用户提交什么函数名都行，包括死循环。"""
    arg = flask.request.get_data(as_text=True)
    try:
        return flask.jsonify({"ok": True, "result": vm.call(fn, arg)})
    except ImporError as ex:
        payload = ex.as_dict()
        return flask.jsonify(payload), (408 if ex.status == -5 else 422)


@app.get("/")
def index():
    return flask.render_template("index.html")


if __name__ == "__main__":
    app.run(port=8000, debug=False)
