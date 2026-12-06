import os, sys
root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root); os.chdir(root)
from impor import interpreter as I

CASES = {
"计数器": "var s = 0\nvar i = 0\nwhile i < 1000 { s = s + i * 2\n i = i + 1 }\nprint(s)\nprint(i)\n",
"一次都不进": "var i = 10\nvar s = 0\nwhile i < 5 { s = s + 1\n i = i + 1 }\nprint(s)\nprint(i)\n",
"恰好不进": "var i = 5\nvar s = 0\nwhile i < 5 { s = s + 1\n i = i + 1 }\nprint(s)\nprint(i)\n",
"恰好一圈": "var i = 4\nvar s = 0\nwhile i < 5 { s = s + i\n i = i + 1 }\nprint(s)\nprint(i)\n",
"倒着数": "var i = 5\nvar s = 0\nwhile i > 0 { s = s + i\n i = i - 1 }\nprint(s)\nprint(i)\n",
"倒着不进": "var i = 0\nvar s = 0\nwhile i > 0 { s = s + i\n i = i - 1 }\nprint(s)\nprint(i)\n",
"变量上界": "var n = 37\nvar i = 0\nvar s = 0\nwhile i < n { s = s + 1\n i = i + 1 }\nprint(s)\nprint(i)\n",
"上界在体里被改": "var n = 5\nvar i = 0\nvar s = 0\nwhile i < n { s = s + 1\n n = n\n i = i + 1 }\nprint(s)\nprint(i)\n",
"体里读循环变量": "var i = 0\nvar s = 0\nwhile i < 10 { s = s + i * i\n i = i + 1 }\nprint(s)\n",
"循环变量被再用": "var i = 0\nvar j = 0\nwhile i < 6 { j = i * 3\n i = i + 1 }\nprint(j)\nprint(i)\n",
"嵌套计数": "var s = 0\nvar i = 0\nwhile i < 20 { var j = 0\n while j < 20 { s = s + 1\n j = j + 1 }\n i = i + 1 }\nprint(s)\n",
"内层倒着": "var s = 0\nvar i = 0\nwhile i < 5 { var j = 5\n while j > 0 { s = s + j\n j = j - 1 }\n i = i + 1 }\nprint(s)\n",
"溢出累加": "var i = 0\nvar s = 0\nwhile i < 100 { s = s + 9223372036854775807\n i = i + 1 }\nprint(s)\n",
"乘法溢出": "var i = 0\nvar s = 1\nwhile i < 90 { s = s * 1000000000\n i = i + 1 }\nprint(s)\n",
"大界不精简": "var i = 4611686018427387904\nvar s = 0\nvar k = 0\nwhile k < 3 { s = s + 1\n k = k + 1 }\nprint(s)\nprint(i)\n",
"函数调用": "def add(a, b) { return a + b }\nvar t = 0\nvar k = 0\nwhile k < 5000 { t = add(t, k)\n k = k + 1 }\nprint(t)\n",
"字符串累积": 'var txt = ""\nvar j = 0\nwhile j < 200 { txt = txt + "x"\n j = j + 1 }\nprint(len(txt))\n',
"浮点循环": "var f = 0.5\nvar k = 0\nwhile k < 100 { f = f + 1.5\n k = k + 1 }\nprint(f)\n",
"顶格边界": "var i = 9223372036854775805\nvar s = 0\nwhile i < 9223372036854775807 { s = s + 1\n i = i + 1 }\nprint(s)\nprint(i)\n",
"步长不是1": "var i = 0\nvar s = 0\nwhile i < 100 { s = s + 1\n i = i + 3 }\nprint(s)\nprint(i)\n",
"负上界倒着数": "var i = 0\nvar s = 0\nwhile i > -5 { s = s + 1\n i = i - 1 }\nprint(s)\nprint(i)\n",
}


def run(code, fast):
    p = os.path.join(os.environ["TEMP"], "_diff_case.impor")
    open(p, "w", encoding="utf-8").write(code)
    ast = I.parse_source(I.strip_header(code), filename=p)
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[], filename=p,
                       fast_mode=True, int64_mode=True)
    if not fast:
        it._fast_while = lambda n: None
        it._fast_def = lambda f: None
    err = None
    try:
        it.run(ast)
    except I.ImporException as e:
        err = "%s|%s|%s|%s" % (e.name, e.msg, e.lineno, e.col)
    except Exception as e:
        err = "PYTHON:%s:%s" % (type(e).__name__, e)
    return out, err


bad = 0
for name, code in CASES.items():
    a = run(code, True)
    b = run(code, False)
    if a != b:
        bad += 1
        print("!! %s\n   fast: %s\n   slow: %s" % (name, a, b))
    else:
        print("ok %-10s %s" % (name, a[0] if a[0] else a[1]))
print("\n差异数:", bad, "/", len(CASES))