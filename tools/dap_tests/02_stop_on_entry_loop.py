import json, os, subprocess

ROOT = r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
DAP = os.path.join(ROOT, "tools", "impor_dap.exe")
DEMO = os.path.join(os.environ["TEMP"], "dap_loop.impor")

SRC = '''var n = 0
for i in range(3)
    n = n + i
print(n)
'''
with open(DEMO, "w", encoding="utf-8") as f:
    f.write(SRC)

proc = subprocess.Popen([DAP], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
seq = [0]
events = []

def send(command, arguments=None):
    seq[0] += 1
    msg = {"seq": seq[0], "type": "request", "command": command}
    if arguments is not None:
        msg["arguments"] = arguments
    b = json.dumps(msg).encode("utf-8")
    proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(b) + b)
    proc.stdin.flush()

def read_exact(f, n):
    buf = b""
    while len(buf) < n:
        c = f.read(n - len(buf))
        if not c:
            return None
        buf += c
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
    return json.loads(d.decode("utf-8")) if d else None

def until(pred, limit=300):
    for _ in range(limit):
        m = read_msg()
        if m is None:
            return None
        if m.get("type") == "event":
            events.append(m)
        if pred(m):
            return m
    return None

fails = []
def check(c, label, extra=""):
    print(("  OK   " if c else "  FAIL ") + label + ("" if c else "  " + str(extra)))
    if not c:
        fails.append(label)

def top_line():
    send("stackTrace", {"threadId": 1})
    r = until(lambda m: m.get("type") == "response" and m.get("command") == "stackTrace")
    fr = (r or {}).get("body", {}).get("stackFrames") or [{}]
    return fr[0].get("line")

send("initialize", {"adapterID": "impor", "linesStartAt1": True, "pathFormat": "path"})
until(lambda m: m.get("type") == "response" and m.get("command") == "initialize")
send("launch", {"program": DEMO, "stopOnEntry": True})
until(lambda m: m.get("event") == "initialized")
send("setBreakpoints", {"source": {"path": DEMO}, "breakpoints": [{"line": 3}]})
until(lambda m: m.get("command") == "setBreakpoints")
send("configurationDone", {})

st = until(lambda m: m.get("event") == "stopped")
check((st or {}).get("body", {}).get("reason") == "step", "stopOnEntry 在入口停下", (st or {}).get("body"))
line = top_line()
check(line == 1, "入口停在第一行", line)

hits = []
for _ in range(4):
    send("continue", {})
    st = until(lambda m: m.get("event") in ("stopped", "terminated"))
    if st is None:
        break
    if st.get("event") == "terminated":
        break
    hits.append(top_line())

check(hits == [3, 3, 3], "循环内断点命中 3 次（第 3 行）", hits)

out = "".join(e.get("body", {}).get("output", "") for e in events if e.get("event") == "output")
check(out.strip().endswith("3"), "最终输出 3", repr(out))
proc.kill()
print()
print("全部通过" if not fails else "失败：" + " / ".join(fails))