import json, os, subprocess, sys, time

ROOT = r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
DAP = os.path.join(ROOT, "tools", "impor_dap.exe")
DEMO = os.path.join(os.environ["TEMP"], "dap_demo.impor")

SRC = '''def add(a, b)
    return a + b

var x = 1
var y = 2
var s = add(x, y)
print("sum", s)
for i in range(3)
    print(i)
print("done")
'''

with open(DEMO, "w", encoding="utf-8") as f:
    f.write(SRC)

proc = subprocess.Popen([DAP], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE, bufsize=0)

seq = [0]

def send(command, arguments=None):
    seq[0] += 1
    msg = {"seq": seq[0], "type": "request", "command": command}
    if arguments is not None:
        msg["arguments"] = arguments
    body = json.dumps(msg).encode("utf-8")
    proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    proc.stdin.flush()
    return seq[0]

def read_exact(f, n):
    buf = b""
    while len(buf) < n:
        chunk = f.read(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf

def read_msg():
    headers = {}
    while True:
        line = proc.stdout.readline()
        if not line:
            return None
        line = line.decode("utf-8", "replace").strip()
        if not line:
            break
        k, _, v = line.partition(":")
        headers[k.strip().lower()] = v.strip()
    n = int(headers["content-length"])
    data = read_exact(proc.stdout, n)
    if data is None:
        return None
    return json.loads(data.decode("utf-8"))

events = []
responses = {}

def pump_until(pred, limit=200):
    for _ in range(limit):
        m = read_msg()
        if m is None:
            return None
        if m.get("type") == "event":
            events.append(m)
        elif m.get("type") == "response":
            responses[m.get("command")] = m
        if pred(m):
            return m
    return None

failures = []
def check(cond, label, extra=""):
    if cond:
        print("  OK   " + label)
    else:
        print("  FAIL " + label + ("  " + str(extra) if extra else ""))
        failures.append(label)

print("== 1. initialize ==")
send("initialize", {"clientID": "probe", "adapterID": "impor", "linesStartAt1": True,
                    "columnsStartAt1": True, "pathFormat": "path"})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "initialize")
check(r is not None and r.get("success"), "initialize 成功")
caps = (r or {}).get("body", {})
check(caps.get("supportsConfigurationDoneRequest") is True, "声明 configurationDone 能力")

print("== 2. launch ==")
send("launch", {"program": DEMO, "cwd": ROOT})
r = pump_until(lambda m: m.get("type") == "event" and m.get("event") == "initialized")
check(r is not None, "收到 initialized 事件")

print("== 3. setBreakpoints (第 6 行) ==")
send("setBreakpoints", {"source": {"path": DEMO}, "breakpoints": [{"line": 6}]})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "setBreakpoints")
bps = ((r or {}).get("body") or {}).get("breakpoints") or []
check(len(bps) == 1 and bps[0].get("verified") is True, "断点已确认", bps)

print("== 4. configurationDone -> 应停在第 6 行 ==")
send("configurationDone", {})
st = pump_until(lambda m: m.get("type") == "event" and m.get("event") == "stopped")
check(st is not None, "程序停在断点")
check((st or {}).get("body", {}).get("reason") == "breakpoint", "停止原因是 breakpoint",
      (st or {}).get("body", {}))

print("== 5. stackTrace ==")
send("stackTrace", {"threadId": 1})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "stackTrace")
frames = ((r or {}).get("body") or {}).get("stackFrames") or []
check(len(frames) >= 1, "有栈帧", frames)
check(frames and frames[0].get("line") == 6, "首帧在第 6 行", frames[:1])
check(frames and frames[0].get("name") == "<module>", "首帧名是 <module>", frames[:1])

print("== 6. variables (局部变量) ==")
send("scopes", {"frameId": 0})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "scopes")
scopes = ((r or {}).get("body") or {}).get("scopes") or []
check(len(scopes) == 2, "两个作用域", scopes)
vref = scopes[0].get("variablesReference") if scopes else 0
send("variables", {"variablesReference": vref})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "variables")
vars_list = ((r or {}).get("body") or {}).get("variables") or []
names = {v["name"]: v["value"] for v in vars_list}
check(names.get("x") == "1", "x = 1", names)
check(names.get("y") == "2", "y = 2", names)

print("== 7. evaluate ==")
send("evaluate", {"expression": "x + y", "frameId": 0})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "evaluate")
body = (r or {}).get("body", {})
check(body.get("result") == "3", "x + y = 3", body)

print("== 8. stepIn 进入 add ==")
send("stepIn", {})
st = pump_until(lambda m: m.get("type") == "event" and m.get("event") == "stopped")
check(st is not None and (st or {}).get("body", {}).get("reason") == "step", "单步停下",
      (st or {}).get("body", {}))
send("stackTrace", {"threadId": 1})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "stackTrace")
frames = ((r or {}).get("body") or {}).get("stackFrames") or []
check(len(frames) >= 2, "栈深 >= 2（已进入函数）", frames)
check(frames and frames[0].get("name") == "add", "首帧是 add", frames[:1])
check(frames and frames[0].get("line") in (1, 2), "停在 add 内", frames[:1])

print("== 9. 参数可见 ==")
send("scopes", {"frameId": 0})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "scopes")
scopes = ((r or {}).get("body") or {}).get("scopes") or []
vref = scopes[0].get("variablesReference") if scopes else 0
send("variables", {"variablesReference": vref})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "variables")
names = {v["name"]: v["value"] for v in (((r or {}).get("body") or {}).get("variables") or [])}
check(names.get("a") == "1" and names.get("b") == "2", "add 的形参 a=1 b=2", names)

print("== 10. stepOut 回到模块帧 ==")
send("stepOut", {})
st = pump_until(lambda m: m.get("type") == "event" and m.get("event") == "stopped")
send("stackTrace", {"threadId": 1})
r = pump_until(lambda m: m.get("type") == "response" and m.get("command") == "stackTrace")
frames = ((r or {}).get("body") or {}).get("stackFrames") or []
check(len(frames) == 1 and frames[0].get("name") == "<module>", "已回到模块帧", frames)

print("== 11. continue 到结束 ==")
send("continue", {})
term = pump_until(lambda m: m.get("type") == "event" and m.get("event") == "terminated")
check(term is not None, "收到 terminated")

out = "".join(e.get("body", {}).get("output", "") for e in events if e.get("event") == "output")
print("--- 脚本输出 ---")
print(out.rstrip())
print("---")
check("sum 3" in out, "输出含 sum 3")
check("0" in out and "1" in out and "2" in out, "循环输出 0/1/2")
check("done" in out, "输出含 done")
exited = [e for e in events if e.get("event") == "exited"]
check(bool(exited) and exited[-1].get("body", {}).get("exitCode") == 0, "退出码 0", exited)

try:
    proc.stdin.close()
except Exception:
    pass
proc.wait(timeout=10)
print()
print("结果：%d 项通过，%d 项失败" % (0 if failures else 0, len(failures)))
if failures:
    print("失败项：" + " / ".join(failures))
    sys.exit(1)
print("全部通过")