import os, sys, time
root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root); os.chdir(root)
from impor import interpreter as I

CASES = {
"大整数回退": "var i = 0\nvar s = 1\nwhile i < 40 { s = s * 1000000000\n i = i + 1 }\nprint(s)\n",
"大整数回退2": "var i = 0\nvar s = 0\nwhile i < 5 { s = s + 9223372036854775807\n i = i + 1 }\nprint(s)\n",
"普通循环": "var i = 0\nvar s = 0\nwhile i < 1000 { s = s + i * 3\n i = i + 1 }\nprint(s)\nprint(i)\n",
"调用内联": "def add(a, b) { return a + b }\nvar t = 0\nvar k = 0\nwhile k < 3000 { t = add(t, k)\n k = k + 1 }\nprint(t)\n",
"一次不进": "var i = 9\nvar s = 0\nwhile i < 3 { s = s + 1\n i = i + 1 }\nprint(s)\nprint(i)\n",
"倒着数": "var i = 6\nvar s = 0\nwhile i > 0 { s = s + i\n i = i - 1 }\nprint(s)\nprint(i)\n",
"浮点": "var f = 0.5\nvar k = 0\nwhile k < 50 { f = f + 1.5\n k = k + 1 }\nprint(f)\n",
}


def run(code, fast):
    ast = I.parse_source(I.strip_header(code), filename="c.impor")
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[], filename="c.impor",
                       fast_mode=True, int64_mode=False)
    if not fast:
        it._fast_while = lambda n: None
        it._vm_try = lambda n: False
    err = None
    try:
        it.run(ast)
    except I.ImporException as e:
        err = "%s|%s|%s|%s" % (e.name, e.msg, e.lineno, e.col)
    return out, err


bad = 0
for name, code in CASES.items():
    a = run(code, True)
    b = run(code, False)
    flag = "ok" if a == b else "!!"
    if a != b:
        bad += 1
    print("%s %-10s %s%s" % (flag, name, a[0] if a[0] else a[1],
                             "" if a == b else "  ≠ " + str(b)))
print("默认模式差异数:", bad, "/", len(CASES))

bench = open(os.path.join(os.environ["TEMP"], "_bench_loop.impor"), encoding="utf-8").read()
ast = I.parse_source(I.strip_header(bench), filename="b.impor")


def once():
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[], filename="b.impor",
                       fast_mode=True, int64_mode=False)
    t = time.perf_counter(); it.run(ast); return (time.perf_counter() - t) * 1000, out


once()
xs = sorted(once()[0] for _ in range(7))
print("默认模式整份基准 中位 %.1f ms" % xs[3], once()[1])