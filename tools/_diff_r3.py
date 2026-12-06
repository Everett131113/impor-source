"""5.17.8 第三轮差分：for-range / 表达式内调用 / 多语句函数 / 循环里的 if / 数组下标。

做法与 _diff_fast.py 一致：同一份源码跑两遍，一遍放开全部快速计划（含 C 虚拟机），
一遍把所有快速钩子换成空实现（纯树遍历），逐字比对输出与异常四要素。
"""
import os, sys
root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root); os.chdir(root)
from impor import interpreter as I

CASES = {
"for基本": "var s = 0\nfor i in range(1000) { s = s + i }\nprint(s, i)\n",
"for空": "var i = 7\nfor i in range(0) { }\nprint(i)\n",
"for倒着": "var s = 0\nfor i in range(1000, 0, -1) { s = s + i }\nprint(s, i)\n",
"for变量界": "var n = 500\nvar s = 0\nfor i in range(n) { s = s + 1 }\nprint(s, i)\n",
"for负界": "var s = 0\nfor i in range(-10) { s = s + 1 }\nprint(s, i)\n",
"for改循环变量": "var s = 0\nfor i in range(5) { s = s + 1\n i = 100 }\nprint(s, i)\n",
"for带if": "var s = 0\nfor i in range(100) { if i < 50 { s = s + 1 } else { s = s - 1 } }\nprint(s, i)\n",
"for带elseif": "var a = 0\nvar b = 0\nfor i in range(30) { if i < 10 { a = a + 1 } elseif i < 20 { b = b + 1 } else { a = a - 1 } }\nprint(a, b)\n",
"for里break": "var s = 0\nfor i in range(100) { s = s + 1\n if i > 9 { break } }\nprint(s, i)\n",
"for里continue": "var s = 0\nfor i in range(100) { if i < 90 { continue }\n s = s + 1 }\nprint(s)\n",
"数组递增": "var a = [0, 0, 0]\nvar i = 0\nwhile i < 1000 { a[0] = a[0] + 1\n a[1] = a[1] + 2\n i = i + 1 }\nprint(a)\n",
"数组for": "var a = [1, 2, 3]\nfor i in range(3) { a[i] = a[i] * 10 }\nprint(a)\n",
"数组越界读": "var a = [1, 2]\nprint(a[5])\n",
"数组越界写": "var a = [1, 2]\nvar i = 0\nwhile i < 10 { a[i] = i\n i = i + 1 }\n",
"数组负下标": "var a = [1, 2, 3]\nprint(a[-1])\n",
"数组别名": "var a = [0]\nvar b = a\na[0] = a[0] + 5\nprint(b)\n",
"数组浮点": "var a = [1.5, 2.5]\nvar i = 0\nvar s = 0.0\nwhile i < 2 { s = s + a[i]\n i = i + 1 }\nprint(s)\n",
"数组字符串": 'var a = ["x", "y"]\nvar s = ""\nfor i in range(2) { s = s + a[i] }\nprint(s)\n',
"数组空": "var a = []\nvar i = 0\nwhile i < 3 { print(a[0])\n i = i + 1 }\n",
"while带if": "var s = 0\nvar i = 0\nwhile i < 100 { if i < 50 { s = s + 2 } else { s = s - 1 }\n i = i + 1 }\nprint(s, i)\n",
"while嵌套if": "var s = 0\nvar i = 0\nwhile i < 100 { if i < 50 { if i < 25 { s = s + 3 } else { s = s + 1 } } else { s = s - 1 }\n i = i + 1 }\nprint(s)\n",
"表达式里调用": "def g(a, b) { return a + b }\nvar s = 0\nvar i = 0\nwhile i < 500 { s = s + g(0, i)\n i = i + 1 }\nprint(s)\n",
"表达式两次调用": "def g(a) { return a * 2 }\nvar s = 0\nvar i = 0\nwhile i < 100 { s = s + g(i) + g(1)\n i = i + 1 }\nprint(s)\n",
"多语句函数": "def f(a, b) { var t = a + b\n t = t - a\n return t }\nvar s = 0\nvar i = 0\nwhile i < 500 { s = s + f(0, i)\n i = i + 1 }\nprint(s)\n",
"多语句函数溢出": "def f(a) { var t = a + 1\n return t }\nprint(f(9223372036854775807))\n",
"多语句未定义": "def f(a) { var t = a + zz\n return t }\nprint(f(1))\n",
"for浮点界": "var i = 0\nfor i in range(1.5) { print(i) }\n",
"for步长2": "var s = 0\nfor i in range(0, 10, 2) { s = s + i }\nprint(s, i)\n",
"for字符串界": 'var i = 0\nfor i in range("a") { print(i) }\n',
"while溢出": "var s = 0\nvar i = 0\nwhile i < 100 { s = s + 9223372036854775807\n i = i + 1 }\nprint(s)\n",
"for里溢出": "var s = 0\nfor i in range(100) { s = s + 9223372036854775807 }\nprint(s)\n",
"数组溢出": "var a = [9223372036854775807]\nvar i = 0\nwhile i < 3 { a[0] = a[0] + 1\n i = i + 1 }\nprint(a)\n",
"数组与if混合": "var a = [0, 0]\nvar i = 0\nwhile i < 100 { if i < 60 { a[0] = a[0] + 1 } else { a[1] = a[1] + i }\n i = i + 1 }\nprint(a)\n",
"双循环共用数组": "var a = [0]\nfor i in range(10) { a[0] = a[0] + i }\nfor j in range(10) { a[0] = a[0] - j }\nprint(a[0])\n",
}

DEFAULT_CASES = {
"默认for": "var s = 0\nfor i in range(1000) { s = s + i }\nprint(s, i)\n",
"默认数组": "var a = [0, 0]\nvar i = 0\nwhile i < 1000 { a[0] = a[0] + 1\n a[1] = a[1] + i\n i = i + 1 }\nprint(a)\n",
"默认大整数": "var s = 1\nvar i = 0\nwhile i < 300 { s = s * 10\n i = i + 1 }\nprint(s)\n",
"默认大整数数组": "var a = [1]\nvar i = 0\nwhile i < 300 { a[0] = a[0] * 10\n i = i + 1 }\nprint(a)\n",
"默认为if": "var s = 0\nfor i in range(100) { if i < 50 { s = s + 1 } else { s = s - 1 } }\nprint(s)\n",
"默认调用": "def g(a, b) { return a + b }\nvar s = 0\nvar i = 0\nwhile i < 500 { s = s + g(0, i)\n i = i + 1 }\nprint(s)\n",
"默认溢出不受限": "var s = 9223372036854775807\nvar t = s + 1\nprint(t)\n",
}


def run(code, fast, int64=True):
    p = os.path.join(os.environ.get("TEMP", "."), "_diff_r3.impor")
    open(p, "w", encoding="utf-8").write(code)
    ast = I.parse_source(I.strip_header(code), filename=p)
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[], filename=p,
                        fast_mode=True, int64_mode=int64)
    if not fast:
        it._fast_while = lambda n: None
        it._fast_for = lambda n: None
        it._fast_def = lambda f: None
        it._vm_try = lambda n: False
        it._vm_try_for = lambda n: False
    err = None
    try:
        it.run(ast)
    except I.ImporException as e:
        err = "%s|%s|%s|%s" % (e.name, e.msg, e.lineno, e.col)
    except Exception as e:
        err = "PYTHON:%s:%s" % (type(e).__name__, e)
    return out, err


def suite(title, cases, int64):
    bad = 0
    for name, code in cases.items():
        a = run(code, True, int64)
        b = run(code, False, int64)
        if a != b:
            bad += 1
            print("!! %s" % name)
            print("   fast:", a)
            print("   slow:", b)
        else:
            print("ok %-10s out=%s err=%s" % (name, a[0][:40], a[1]))
    print("%s 差异数: %d / %d\n" % (title, bad, len(cases)))
    return bad


bad = suite("int64", CASES, True)
bad += suite("默认模式", DEFAULT_CASES, False)
print("总差异:", bad)
sys.exit(1 if bad else 0)