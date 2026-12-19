import json
import queue
import subprocess
import threading

ROOT = r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
EXE = ROOT + r"\tools\impor_dap.exe"
PROG = ROOT + r"\examples\debug_demo.impor"

p = subprocess.Popen([EXE], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

q = queue.Queue()


def reader():
    while True:
        b = p.stdout.read(1)
        if not b:
            break
        q.put(b)


threading.Thread(target=reader, daemon=True).start()


def say(*a):
    print(*a, flush=True)


def send(obj):
    b = json.dumps(obj, ensure_ascii=False).encode("utf-8")
    p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(b))
    p.stdin.write(b)
    p.stdin.flush()


def recv(timeout=8.0):
    hdr = b""
    try:
        while not hdr.endswith(b"\r\n\r\n"):
            hdr += q.get(timeout=timeout)
    except queue.Empty:
        return {"__timeout__": True, "partial_header": hdr.decode("ascii", "replace")}
    ln = 0
    for line in hdr.decode("ascii", "replace").split("\r\n"):
        if line.lower().startswith("content-length:"):
            ln = int(line.split(":", 1)[1].strip())
    body = b""
    try:
        while len(body) < ln:
            body += q.get(timeout=timeout)
    except queue.Empty:
        return {"__timeout__": True, "partial_body": body.decode("utf-8", "replace")}
    return json.loads(body.decode("utf-8"))


def pump(until_event, limit=40, timeout=8.0):
    for _ in range(limit):
        m = recv(timeout)
        if m.get("__timeout__"):
            say("  TIMEOUT:", json.dumps(m, ensure_ascii=False)[:200])
            return None
        t = m.get("type")
        if t == "event":
            say("  EVENT", m.get("event"), json.dumps(m.get("body"), ensure_ascii=False)[:180])
        elif t == "response":
            say("  RESP ", m.get("command"), "success =", m.get("success"))
        else:
            say("  OTHER", json.dumps(m, ensure_ascii=False)[:200])
        if t == "event" and m.get("event") == until_event:
            return m
    return None


say("=== 1. initialize ===")
send({"seq": 1, "type": "request", "command": "initialize", "arguments": {
    "clientID": "vscode", "adapterID": "impor", "linesStartAt1": True,
    "columnsStartAt1": True, "pathFormat": "path",
    "supportsRunInTerminalRequest": True, "supportsStartDebuggingRequest": True}})
r = recv()
if r.get("__timeout__"):
    say("!! initialize 无响应:", json.dumps(r, ensure_ascii=False)[:300])
    p.kill()
    raise SystemExit
say("  success =", r.get("success"))
say("  caps =", json.dumps(r.get("body"), ensure_ascii=False))
say("  合法 JSON，字段数 =", len(r.get("body") or {}))

say("=== 2. 等 initialized ===")
pump("initialized")

say("=== 3. launch ===")
send({"seq": 2, "type": "request", "command": "launch", "arguments": {
    "program": PROG, "name": "调试当前 Impor 脚本", "type": "impor", "request": "launch"}})
r = recv()
say("  launch success =", r.get("success"))

say("=== 4. setBreakpoints line 9 ===")
send({"seq": 3, "type": "request", "command": "setBreakpoints", "arguments": {
    "source": {"path": PROG, "name": "debug_demo.impor"},
    "breakpoints": [{"line": 9}], "lines": [9]}})
r = recv()
say("  setBreakpoints success =", r.get("success"), json.dumps(r.get("body"), ensure_ascii=False))

say("=== 5. configurationDone ===")
send({"seq": 4, "type": "request", "command": "configurationDone", "arguments": {}})
r = recv()
say("  configurationDone success =", r.get("success"))

say("=== 6. 等 stopped ===")
m = pump("stopped", limit=30)

if m:
    say("=== 7. stackTrace ===")
    send({"seq": 5, "type": "request", "command": "stackTrace", "arguments": {"threadId": 1}})
    r = recv()
    frames = (r.get("body") or {}).get("stackFrames") or []
    say("  frames =", [(f.get("name"), f.get("line")) for f in frames])

    say("=== 8. scopes + variables ===")
    send({"seq": 6, "type": "request", "command": "scopes", "arguments": {"frameId": 0}})
    r = recv()
    scopes = (r.get("body") or {}).get("scopes") or []
    say("  scopes =", [(s.get("name"), s.get("variablesReference")) for s in scopes])
    if scopes:
        send({"seq": 7, "type": "request", "command": "variables", "arguments": {
            "variablesReference": scopes[0]["variablesReference"]}})
        r = recv()
        vs = (r.get("body") or {}).get("variables") or []
        say("  locals =", [(v.get("name"), v.get("value")) for v in vs])

    say("=== 9. stepOver ===")
    send({"seq": 8, "type": "request", "command": "next", "arguments": {"threadId": 1}})
    r = recv()
    say("  next success =", r.get("success"))
    pump("stopped", limit=20)

    say("=== 10. continue ===")
    send({"seq": 9, "type": "request", "command": "continue", "arguments": {"threadId": 1}})
    r = recv()
    say("  continue success =", r.get("success"))
    pump("terminated", limit=60)
else:
    say("!! 没有收到 stopped")

try:
    p.wait(3)
except Exception:
    p.kill()
say("=== 退出码", p.returncode, "===")