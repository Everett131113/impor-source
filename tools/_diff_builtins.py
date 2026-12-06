"""5.17.9 差分：常用内置函数接入快速计划。

与 _diff_r3.py 同一套做法：同一份源码跑两遍，一遍放开全部快速计划，
一遍把所有快速钩子换成空实现（纯树遍历），逐字比对打印内容与异常四要素。
重点盯：错误文案、行号列号、参数个数、被用户同名变量/函数覆盖时不得抢跑。
"""
import os
import sys

root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root)
os.chdir(root)
from impor import interpreter as I

W = "var i = 0\nvar n = 0\nwhile i < 3 { %s\n i = i + 1 }\nprint(n)\n"
F = "var n = 0\nfor i in range(3) { %s }\nprint(n)\n"

CASES = {
    # ---- 正常值 ----
    "len字符串": W % "n = n + len(\"abcd\")",
    "len列表": "var a = [1, 2, 3]\n" + W % "n = n + len(a)",
    "len变量": "var s = \"hello\"\n" + W % "n = n + len(s)",
    "str整数": "var s = \"\"\n" + W % "s = s + str(n)",
    "str浮点": "var s = \"\"\n" + W % "s = s + str(1.5)",
    "str布尔": "var s = \"\"\n" + W % "s = s + str(1 < 2)",
    "str列表": "var a = [1, 2]\n" + W % "n = n + len(str(a))",
    "int纯数字": W % "n = n + int(\"12\")",
    "int带空格": W % "n = n + int(\"  7 \")",
    "int带小数": W % "n = n + int(\"3.9\")",
    "int非数字": W % "n = n + int(\"abc\")",
    "int空串": W % "n = n + int(\"\")",
    "int布尔": W % "n = n + int(1 < 2)",
    "int浮点": W % "n = n + int(2.9)",
    "abs整数": W % "n = n + abs(0 - 5)",
    "abs浮点": W % "n = n + int(abs(0 - 2.5))",
    "abs字符串": W % "n = n + abs(\"-3\")",
    "min两参": W % "n = n + min(9, 4)",
    "max两参": W % "n = n + max(9, 4)",
    "min三参": W % "n = n + min(9, 4, 7)",
    "min混合": W % "n = n + min(\"2\", 10)",
    "min空参": W % "n = n + min()",
    "min单参": W % "n = n + min(3)",
    "ord字符": W % "n = n + ord(\"A\")",
    "ord空串": W % "n = n + ord(\"\")",
    "chr码点": "var s = \"\"\n" + W % "s = s + chr(65)",
    "chr越界": W % "n = n + chr(1114112)",
    "chr负数": W % "n = n + chr(0 - 1)",
    "嵌套调用": W % "n = n + len(str(int(\"1234\")))",
    "两条内置": W % "n = n + len(\"ab\") + max(1, 2)",
    # ---- 参数个数 / 类型错误 ----
    "len零参": W % "n = n + len()",
    "len两参": W % "n = n + len(1, 2)",
    "len整数": W % "n = n + len(5)",
    "str零参": W % "n = n + len(str())",
    "abs零参": W % "n = n + abs()",
    "ord两参": W % "n = n + ord(\"a\", \"b\")",
    # ---- 用户覆盖同名词 ----
    "变量覆盖len": "var len = 5\n" + W % "n = n + len",
    "变量覆盖str": "var str = 7\n" + W % "n = n + str",
    "函数覆盖len": "def len(x) { return 42 }\n" + W % "n = n + len(\"abc\")",
    "函数覆盖max": "def max(a, b) { return a - b }\n" + W % "n = n + max(9, 4)",
    "局部覆盖": "def f() { var len = 1\n return len }\n" + W % "n = n + f()",
    "函数体里用len": "def f(s) { return len(s) }\n" + W % "n = n + f(\"abcd\")",
    # ---- 循环外的位置：if 条件 / 打印 / 赋值 ----
    "if里用len": "var s = \"ab\"\nvar i = 0\nvar n = 0\nwhile i < 4 { if len(s) > 1 { n = n + 1 }\n i = i + 1 }\nprint(n)\n",
    "循环后打印": "var s = \"abcd\"\n" + W % "n = n + len(s)" + "print(len(s))\n",
    "for里str": F % "n = n + len(str(i))",
    "for里len": "var s = \"abc\"\n" + F % "n = n + len(s)",
    "for里int": F % "n = n + int(\"2\")",
    "for里拼串": "var s = \"\"\nfor i in range(3) { s = s + str(i) }\nprint(s)\n",
    "for里两条": "var s = \"\"\nfor i in range(3) { s = s + str(i) + str(len(s)) }\nprint(s)\n",
    # ---- 报错位置：调用在第几行第几列 ----
    "错误行号": "var i = 0\nvar n = 0\nwhile i < 3 {\n  n = n + len(5)\n  i = i + 1\n}\n",
    "错误在for里": "for i in range(3) {\n  print(len(5))\n}\n",
    "错误在第二句": "var i = 0\nvar n = 0\nwhile i < 3 { n = n + 1\n n = n + ord(\"\")\n i = i + 1 }\n",
    # ---- 溢出与 int64 闸门 ----
    "len结果加溢出": W % "n = n + len(\"ab\") * 9223372036854775807",
    "str之后比大小": "var s = \"a\"\n" + W % "n = n + len(s + str(n))",
    "min返回浮点": W % "n = n + int(min(1.5, 2))",
    # ---- 字符串 + 数字（计划里要抛与树遍历同一句话、同一位置）----
    "int加字符串": W % "n = n + \"2\"",
    "字符串加int": "var s = \"a\"\n" + W % "s = s + 1",
    "字符串加字符串": "var s = \"a\"\n" + W % "s = s + \"b\"",
    "浮点加字符串": "var s = \"a\"\n" + W % "s = 1.5 + s",
}

DEFAULT_CASES = {
    "默认str": "var s = \"\"\n" + W % "s = s + str(n)",
    "默认len": "var s = \"abc\"\n" + W % "n = n + len(s)",
    "默认for": "var s = \"\"\nfor i in range(3) { s = s + str(i) }\nprint(s)\n",
    "默认大整数str": "var i = 0\nvar n = 0\nwhile i < 20 { n = n * 10 + 7\n i = i + 1 }\nprint(len(str(n)))\n",
    "默认溢出不限": "var s = \"\"\nvar i = 0\nwhile i < 3 { s = s + str(9223372036854775807 * 10)\n i = i + 1 }\nprint(s)\n",
}


def run(code, fast, int64=True):
    p = os.path.join(os.environ.get("TEMP", "."), "_diff_builtins.impor")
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
            print("ok %-14s out=%s err=%s" % (name, a[0][:36], a[1]))
    print("%s 差异数: %d / %d\n" % (title, bad, len(cases)))
    return bad


bad = suite("int64", CASES, True)
bad += suite("默认模式", DEFAULT_CASES, False)
print("总差异:", bad)
sys.exit(1 if bad else 0)