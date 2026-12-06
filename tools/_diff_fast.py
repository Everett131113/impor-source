import os, sys, subprocess, textwrap
root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root); os.chdir(root)
from impor import interpreter as I

CASES = {
"计数器": "var s = 0\nvar i = 0\nwhile i < 1000 { s = s + i * 2\n i = i + 1 }\nprint(s)\nprint(i)\n",
"溢出循环": "var i = 0\nvar s = 0\nwhile i < 100 { s = s + 9223372036854775807\n i = i + 1 }\nprint(s)\n",
"溢出立刻": "var a = 9223372036854775807\nvar b = 1\nvar c = a + b\nprint(c)\n",
"字符串累积": 'var txt = ""\nvar j = 0\nwhile j < 100 { txt = txt + "x"\n j = j + 1 }\nprint(txt)\nprint(len(txt))\n',
"浮点累加": "var f = 0.5\nvar k = 0\nwhile k < 100 { f = f + 1.5\n k = k + 1 }\nprint(f)\n",
"混合字符串初值": 'var s = "a"\nvar k = 0\nwhile k < 5 { s = s + "b"\n k = k + 1 }\nprint(s)\n',
"函数调用": "def add(a, b) { return a + b }\nvar t = 0\nvar k = 0\nwhile k < 1000 { t = add(t, k)\n k = k + 1 }\nprint(t)\n",
"函数溢出": "def add(a, b) { return a + b }\nvar t = 9223372036854775807\nvar r = add(t, 1)\nprint(r)\n",
"函数体内嵌": "def f(a, b) { return a * 100 + b }\nvar s = 0\nvar k = 0\nwhile k < 100 { s = s + f(k, 2)\n k = k + 1 }\nprint(s)\n",
"循环里改字符串": 'var s = 0\nvar txt = ""\nvar k = 0\nwhile k < 10 { s = s + k\n k = k + 1 }\nprint(s)\n',
"布尔条件": "var k = 0\nvar s = 0\nwhile k < 50 { s = s + 1\n k = k + 1 }\nprint(s)\n",
"嵌套循环": "var s = 0\nvar i = 0\nwhile i < 30 { var j = 0\n while j < 30 { s = s + 1\n j = j + 1 }\n i = i + 1 }\nprint(s)\n",
"catch溢出": "try {\n var i = 0\n var s = 0\n while i < 100 { s = s + 9223372036854775807\n i = i + 1 }\n print(s)\n} catch e {\n print(\"caught\")\n}\n",
"负溢出": "var i = 0\nvar s = 0\nwhile i < 200 { s = s - 9223372036854775807\n i = i + 1 }\nprint(s)\n",
"除零": "var i = 0\nwhile i < 3 { var x = 1 / 0\n i = i + 1 }\n",
"乘法溢出": "var i = 0\nvar s = 1\nwhile i < 80 { s = s * 1000000000\n i = i + 1 }\nprint(s)\n",
"函数递归": "def fib(n) { if n < 2 { return n }\n return fib(n - 1) + fib(n - 2) }\nprint(fib(12))\n",
"函数字符串": 'def cat(a) { return a + "z" }\nprint(cat("q"))\n',
"方法调用": "class A { def hi(x) { return x + 1 } }\nvar a = A()\nprint(a.hi(4))\n",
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
    ok = a == b
    if not ok:
        bad += 1
        print("!! %s" % name)
        print("   fast:", a)
        print("   slow:", b)
    else:
        print("ok %-8s out=%s err=%s" % (name, a[0], a[1]))
print("\n差异数:", bad, "/", len(CASES))