import json, os, subprocess

ROOT = r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
DAP = os.path.join(ROOT, "tools", "impor_dap.exe")
DEMO = os.path.join(os.environ["TEMP"], "dap_over.impor")
open(DEMO, "w", encoding="utf-8").write('''def add(a, b)
    return a + b

var s = add(1, 2)
var t = s + 10
print(t)
''')

proc = subprocess.Popen([DAP], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
seq = [0]
fires = []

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

def info():
    send("stackTrace", {"threadId": 1})
    r = until(lambda m: m.get("command") == "stackTrace" and m.get("type") == "response")
    fr = r["body"]["stackFrames"]
    return fr[0]["line"], len(fr), fr[0]["name"]

fails = []
def check(c, label, extra=""):
    print(("  OK   " if c else "  FAIL ") + label + ("" if c else "  " + str(extra)))
    if not c:
        fails.append(label)

send("initialize", {"adapterID": "impor"})
until(lambda m: m.get("command") == "initialize")
send("launch", {"program": DEMO})
until(lambda m: m.get("event") == "initialized")
send("setBreakpoints", {"source": {"path": DEMO}, "breakpoints": [{"line": 4}]})
until(lambda m: m.get("command") == "setBreakpoints")
send("configurationDone", {})
until(lambda m: m.get("event") == "stopped")
line, depth, name = info()
check(line == 4, "停在第 4 行", line)

send("next", {})
until(lambda m: m.get("event") == "stopped")
line, depth, name = info()
check(line == 5 and depth == 1, "next 越过函数调用，停在 5 行且没进栈", (line, depth, name))

send("stepIn", {})
until(lambda m: m.get("event") == "stopped")
line, depth, name = info()
check(depth == 1 and line == 6, "普通语句上的 stepIn 等价于前进一行", (line, depth))

send("continue", {})
until(lambda m: m.get("event") == "terminated")
proc.kill()
print()
print("全部通过" if not fails else "失败：" + " / ".join(fails))