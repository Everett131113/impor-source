import json, os, subprocess

ROOT = r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
DAP = os.path.join(ROOT, "tools", "impor_dap.exe")
DEMO = os.path.join(os.environ["TEMP"], "dap_exc.impor")
open(DEMO, "w", encoding="utf-8").write('''print("before")
raise "boom"
print("after")
''')

proc = subprocess.Popen([DAP], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
seq = [0]

def send(c, a=None):
    seq[0] += 1
    m = {"seq": seq[0], "type": "request", "command": c}
    if a is not None:
        m["arguments"] = a
    b = json.dumps(m).encode()
    proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(b) + b)
    proc.stdin.flush()

def read_exact(f, n):
    buf = b""
    while len(buf) < n:
        x = f.read(n - len(buf))
        if not x:
            return None
        buf += x
    return buf

def read_msg():
    h = {}
    while True:
        line = proc.stdout.readline()
        if not line:
            return None
        line = line.decode("utf-8", "replace").strip()
        if not line:
            break
        k, _, v = line.partition(":")
        h[k.strip().lower()] = v.strip()
    d = read_exact(proc.stdout, int(h["content-length"]))
    return json.loads(d.decode()) if d else None

def until(pred, limit=300):
    for _ in range(limit):
        m = read_msg()
        if m is None:
            return None
        if pred(m):
            return m
    return None

fails = []
def check(c, label, extra=""):
    print(("  OK   " if c else "  FAIL ") + label + ("" if c else "  " + str(extra)))
    if not c:
        fails.append(label)

send("initialize", {"adapterID": "impor"})
until(lambda m: m.get("command") == "initialize")
send("launch", {"program": DEMO})
until(lambda m: m.get("event") == "initialized")
send("setBreakpoints", {"source": {"path": DEMO}, "breakpoints": []})
until(lambda m: m.get("command") == "setBreakpoints")
send("setExceptionBreakpoints", {"filters": ["uncaught"]})
until(lambda m: m.get("command") == "setExceptionBreakpoints")
send("configurationDone", {})

st = until(lambda m: m.get("event") in ("stopped", "terminated"))
check(st is not None and st.get("event") == "stopped", "异常处停下", st)
body = (st or {}).get("body", {})
check(body.get("reason") == "exception", "停止原因是 exception", body)
check("boom" in str(body), "描述里带异常消息", body)

send("exceptionInfo", {"threadId": 1})
r = until(lambda m: m.get("command") == "exceptionInfo")
ib = (r or {}).get("body", {})
check("boom" in str(ib), "exceptionInfo 返回消息", ib)

send("continue", {})
t = until(lambda m: m.get("event") == "terminated")
check(t is not None, "继续后收到 terminated")
proc.kill()
print()
print("全部通过" if not fails else "失败：" + " / ".join(fails))