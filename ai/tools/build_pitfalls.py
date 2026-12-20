#!/usr/bin/env python3
"""Build conformance/pitfalls.json from the Appendix E "error museum" (27 exhibits).

Each record separates what the textbook says (`doc`) from what the current
backend was observed to do (`observed`) and which existing conformance case
already pins the current behaviour (`locked_by`). Conformance assertions must
follow the current runtime, not a stale textbook paragraph.

Status legend
-------------
locked            an existing conformance case already pins the current behaviour
drift             textbook claim disagrees with the current backend; current
                  behaviour wins (see locked_by or observed)
historical_fixed  a textbook-recorded historical gap that the current release
                  has fixed; not pinned by a dedicated conformance case
gap_silent        unimplemented or silently accepted; must NOT become a
                  compile-rejection case in conformance/errors
guidance          a usage pattern / convention with no independently
                  reproducible assertion
external_gate     covered by a tests/ or other gate outside the conformance tree
split             one exhibit covers several behaviours with mixed status
                  (see notes / observed)
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
CONF = ROOT / "conformance"

ITEMS = [
    {
        "id": "E01",
        "source": {"appendix": "E01", "line": 8919, "topic": "整数溢出"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "同一行 print(极限 + 1)，编辑器输出 9223372036854775808，命令行报 E1012 整数溢出。",
            "truth": "int64 是交付口径，不是解释器的物理极限；run/build/native/vm/wasm 按 64 位，repl 与图形编辑器走裸解释器任意精度。",
            "workaround": "要任意精度把 --big 写在文件名前面；交付前先用 check-int 过字面量，运行期溢出需自行代值试。",
        },
        "status": "external_gate",
        "locked_by": ["tests/test_v4_backend_parity"],
        "observed": None,
        "notes": "运行期溢出由后端一致性探针覆盖，不在 conformance stdout 逐字节比对内。",
    },
    {
        "id": "E02",
        "source": {"appendix": "E02", "line": 8929, "topic": "整除与浮点除法"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "7 / 2 得 3.5，分页算出来的页数带小数。",
            "truth": "/ 永远得浮点，整除要用 div()。",
            "workaround": "div(7, 2) 得 3；要向上取整自己补一步。",
        },
        "status": "locked",
        "locked_by": ["cases/17_div_mod", "cases/02_float"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E03",
        "source": {"appendix": "E03", "line": 8937, "topic": "负数取模符号"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "-7 % 3 得到 -1，不是预期的 2。",
            "truth": "% 的结果符号跟着被除数走（教材口径）。",
            "workaround": "环状下标自己补正：(i % n + n) % n。",
        },
        "status": "drift",
        "locked_by": ["cases/133_unary_minus_binding"],
        "observed": {
            "kind": "golden",
            "locked_by_case": "cases/133_unary_minus_binding",
            "current_behavior": "-7 % 3 现行 = 2（Python 语义）；教材旧口径 -1 已滞后。",
        },
        "notes": "断言以现行 golden 为准，不要照抄教材的 -1。",
    },
    {
        "id": "E04",
        "source": {"appendix": "E04", "line": 8945, "topic": "幂运算符"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "想写平方，用两个星号，结果语法错（教材口径）。",
            "truth": "教材称这门语言没有幂运算符。",
            "workaround": "教材口径：x * x，或者写循环连乘。",
        },
        "status": "drift",
        "locked_by": [],
        "observed": {
            "kind": "probed",
            "backend": "impor/imporc.exe build + 产物运行",
            "code": "print(2 ** 3)",
            "build_rc": 0,
            "run_rc": 0,
            "stdout": "8",
            "current_behavior": "现行 ** 是幂运算符（2 ** 3 = 8）；教材『无幂运算符』已滞后。",
        },
        "notes": "现行幂语义未锁 golden；若要回归，先补 cases 用例并由 check.bat -UpdateGolden 双编译器互证生成基准。",
    },
    {
        "id": "E05",
        "source": {"appendix": "E05", "line": 8953, "topic": "后缀自增自减"},
        "category": "diagnostic_contract",
        "doc": {
            "symptom": "i++ 报 E2002 无法解析的记号 '++'（教材口径）。",
            "truth": "++、-- 只是词法层记号，语句层不接受（教材口径）。",
            "workaround": "i += 1。",
        },
        "status": "split",
        "locked_by": ["errors/017_increment_postfix_rejected"],
        "observed": {
            "kind": "probed",
            "backend": "impor/imporc.exe build + 产物运行",
            "plus_plus": {"code": "var i = 1\\ni++\\nprint(i)", "build_rc": 1, "stdout_contains": "表达式错误", "rejected": True},
            "minus_minus": {"code": "var i = 1\\ni--\\nprint(i)", "build_rc": 0, "run_rc": 0, "stdout": "1", "rejected": False, "note": "-- 静默放行且未递减，是不对称缺口。"},
        },
        "notes": "++ 编译拒绝由 errors/017 锁；-- 静默放行不构成编译拒绝断言，未进 errors/。",
    },
    {
        "id": "E06",
        "source": {"appendix": "E06", "line": 8961, "topic": "布尔与整数比较"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "1 == true 为真，判断『是不是布尔』的判断全失效（教材口径）。",
            "truth": "教材称布尔和整数比较时当数值看，true 等于 1。",
            "workaround": "判类型用 type(x) == \"bool\"。",
        },
        "status": "drift",
        "locked_by": ["cases/06_bool_cmp"],
        "observed": {
            "kind": "golden",
            "locked_by_case": "cases/06_bool_cmp",
            "current_behavior": "1 == true -> False，0 == false -> False；bool 是独立类型，教材『为真』已滞后。",
        },
        "notes": "",
    },
    {
        "id": "E07",
        "source": {"appendix": "E07", "line": 8969, "topic": "字符串插值花括号"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "字符串里的 {名字} 被当成插值，原样输出做不到。",
            "truth": "插值是默认行为。",
            "workaround": "\\{ 和 \\}。",
        },
        "status": "locked",
        "locked_by": ["cases/138_string_interp", "cases/141_interp_guard"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E08",
        "source": {"appendix": "E08", "line": 8977, "topic": "字符串成员方法"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "\"abc\".upper() 解析失败，检查了十遍引号（教材口径）。",
            "truth": "教材称字符串不是对象，没有成员方法。",
            "workaround": "教材口径：upper(\"abc\")，所有字符串操作都是函数。",
        },
        "status": "drift",
        "locked_by": [],
        "observed": {
            "kind": "probed",
            "backend": "impor/imporc.exe build + 产物运行",
            "code": "print(\"abc\".upper())",
            "build_rc": 0,
            "run_rc": 0,
            "stdout": "ABC",
            "current_behavior": "现行方法式调用可用；教材『无成员方法、只能函数式』已滞后。",
        },
        "notes": "现行方法式与函数式两种写法的兼容范围未单独锁 conformance 用例。",
    },
    {
        "id": "E09",
        "source": {"appendix": "E09", "line": 8987, "topic": "arrsort 是否改原表"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "arrsort(a) 之后 a 丝毫未变，重启编辑器也没用（教材口径）。",
            "truth": "教材称 arrsort 返回新表、从不改原表；arrrev/arrinsert/arrremove 同理。",
            "workaround": "教材口径：set a = arrsort(a)；只有 arrappend 和 arrpop 会动原表。",
        },
        "status": "historical_fixed",
        "locked_by": [],
        "observed": {
            "kind": "doc_record",
            "source": "ai/README.md 2026-12-14 记录",
            "current_behavior": "现行 rt_arrsort_inplace 原地排序、返回 none，与教材『返回新表不改原表』相反。",
        },
        "notes": "现行原地语义未单独锁 conformance 用例。",
    },
    {
        "id": "E10",
        "source": {"appendix": "E10", "line": 8995, "topic": "arrremove 按值不是下标"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "arrremove(a, 0) 报『找不到元素 0』（教材口径）。",
            "truth": "参数是值，不是下标。",
            "workaround": "先取值再删，或者按下标自己重建一张表。",
        },
        "status": "guidance",
        "locked_by": [],
        "observed": None,
        "notes": "现行 arrremove 签名/行为本轮未实跑复核，未锁断言。",
    },
    {
        "id": "E11",
        "source": {"appendix": "E11", "line": 9003, "topic": "arrpop 改原表"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "以为 arrpop 只是看一眼最后一个元素。",
            "truth": "它改原表，并返回被弹出的值。",
            "workaround": "不想改就自己取 a[len(a) - 1]。",
        },
        "status": "guidance",
        "locked_by": [],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E12",
        "source": {"appendix": "E12", "line": 9011, "topic": "字典缺键"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "d[\"不存在的键\"] 报错退出。",
            "truth": "下标取不到就报错，这是刻意的。",
            "workaround": "教材函数式口径：get(d, 键, 默认值)。",
        },
        "status": "locked",
        "locked_by": ["cases/143_dict_read"],
        "observed": {
            "kind": "golden",
            "locked_by_case": "cases/143_dict_read",
            "current_behavior": "d[k] 未命中是键错误；d.get(k, fb) 给默认值，d.get(k) 未命中给 nil，d.has(k) 判存在。",
        },
        "notes": "现行 get 是方法式 d.get(k, fb)；教材函数式 get(d, k, fb) 写法已滞后。",
    },
    {
        "id": "E13",
        "source": {"appendix": "E13", "line": 9019, "topic": "边遍历边删"},
        "category": "usage_guidance",
        "doc": {
            "symptom": "循环里删元素，结果漏掉了一批。",
            "truth": "删完下标整体前移，循环还按旧位置走。",
            "workaround": "先记下要删的值，遍历完再统一处理。",
        },
        "status": "guidance",
        "locked_by": [],
        "observed": None,
        "notes": "行为依赖具体代码写法，没有可独立复现的语言断言。",
    },
    {
        "id": "E14",
        "source": {"appendix": "E14", "line": 9029, "topic": "默认参数"},
        "category": "diagnostic_contract",
        "doc": {
            "symptom": "按 E1099 建议写默认参数，换来 E2007 默认参数尚未实现（教材口径）。",
            "truth": "教材称文档和实现不在一个版本上。",
            "workaround": "教材口径：可选参数用 none 当哨兵，函数里自己判断。",
        },
        "status": "drift",
        "locked_by": ["cases/003_default_param"],
        "observed": {
            "kind": "golden",
            "locked_by_case": "cases/003_default_param",
            "current_behavior": "def g(a, b = 1) 现行编译运行成功，g(1) 输出 1；默认参数现行已支持，教材『未实现』已滞后。",
        },
        "notes": "",
    },
    {
        "id": "E15",
        "source": {"appendix": "E15", "line": 9037, "topic": "多参 lambda 写法"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "lambda a, b: a + b 解析失败（教材口径）。",
            "truth": "教材称多参数要加括号。",
            "workaround": "教材口径：lambda (a, b): a + b。",
        },
        "status": "gap_silent",
        "locked_by": ["cases/101_lambda"],
        "observed": {
            "kind": "probed",
            "backend": "impor/imporc.exe build + 产物运行",
            "code": "var g = lambda a, b: a + b",
            "build_rc": 0,
            "run_rc": 0,
            "stdout": "True",
            "current_behavior": "无括号多参 lambda 编译放行，但未调用即输出 True，结果可疑；括号写法以 ai/examples 与规格片段为准。",
        },
        "notes": "不把无括号形态写成拒绝断言；其现行语义可疑，留待规格/用例复核。",
    },
    {
        "id": "E16",
        "source": {"appendix": "E16", "line": 9045, "topic": "闭包与外层作用域"},
        "category": "usage_guidance",
        "doc": {
            "symptom": "闭包内改了外层变量，外面读到的还是旧值。",
            "truth": "作用域是显式的，不说就是新建。",
            "workaround": "改外层用 nonlocal set，改全局用 global set。",
        },
        "status": "guidance",
        "locked_by": [],
        "observed": None,
        "reference": "ai/keywords.json#nonlocal, ai/keywords.json#global",
        "notes": "",
    },
    {
        "id": "E17",
        "source": {"appendix": "E17", "line": 9053, "topic": "空类体与 struct 方法"},
        "category": "diagnostic_contract",
        "doc": {
            "symptom": "class 空 报错；在 struct 里写方法也报错（教材口径）。",
            "truth": "类体不能为空；struct 只装数据。",
            "workaround": "类里至少放一个字段或方法；要行为就用 class。",
        },
        "status": "split",
        "locked_by": ["errors/018_empty_class_needs_block"],
        "observed": {
            "kind": "probed",
            "backend": "impor/imporc.exe build",
            "empty_class": {"code": "class Box", "build_rc": 1, "stdout_contains": "class 需要缩进块", "rejected": True},
            "struct_method": {"rejected": None, "note": "struct 内写方法的现行拒绝行为本轮未探测，未锁断言。"},
        },
        "notes": "仅空类体拒绝由 errors/018 锁。",
    },
    {
        "id": "E18",
        "source": {"appendix": "E18", "line": 9061, "topic": "字段访问必须显式 self"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "方法里直接写字段名，报未定义。",
            "truth": "访问字段必须显式。",
            "workaround": "self.字段。",
        },
        "status": "locked",
        "locked_by": ["cases/117_this_alias", "cases/135_parent_class_fields"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E19",
        "source": {"appendix": "E19", "line": 9071, "topic": "use 不造模块对象"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "use 文件模块 之后写 fs.read(...)，报未定义。",
            "truth": "use 只把名字倒进来，不造模块对象。",
            "workaround": "要对象就用 import 名 as 别名。",
        },
        "status": "locked",
        "locked_by": ["cases/131_module_as_value", "cases/132_nested_imports", "cases/128_import_std_collections"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E20",
        "source": {"appendix": "E20", "line": 9079, "topic": "便携版模块打包路径"},
        "category": "packaging_env",
        "doc": {
            "symptom": "impor run 报 E1015 模块未找到，同一个脚本用 Impor.py 正常（教材口径）。",
            "truth": "系统里的 impor 指向便携版，便携版没把 impor/std 打进包；5.17.0 打包清单已补上该目录。",
            "workaround": "升级到 5.17.0 以上；升级不了就用目录里的 Impor.py 或 impor.bat。",
        },
        "status": "historical_fixed",
        "locked_by": [],
        "observed": None,
        "notes": "打包/环境问题，不是语言语义断言，不进 conformance。",
    },
    {
        "id": "E21",
        "source": {"appendix": "E21", "line": 9087, "topic": "args 是函数少写括号"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "len(args) 报 object of type 'function' has no len()。",
            "truth": "args 是函数，不是变量。",
            "workaround": "args()。",
        },
        "status": "gap_silent",
        "locked_by": [],
        "observed": None,
        "notes": "ai/README 已知缺口：args 在原生实现未落地、规格列为禁用；教材『少写括号』口径与现行未落地状态并存。",
    },
    {
        "id": "E22",
        "source": {"appendix": "E22", "line": 9095, "topic": "裸 catch 吞异常"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "输出全是 0，程序不报错。",
            "truth": "裸 catch 在缩进块下会静默吞掉异常，块体也不执行（教材口径）。",
            "workaround": "永远写 catch e，并用 e.msg 打日志。",
        },
        "status": "locked",
        "locked_by": ["cases/136_untyped_catch", "cases/105_try_catch"],
        "observed": None,
        "notes": "catch 形态由 136/105 覆盖；『裸 catch 块体不执行』这一现行细节本轮未单独复核。",
    },
    {
        "id": "E23",
        "source": {"appendix": "E23", "line": 9103, "topic": "错误对象暴露字段"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "e.cause、e.stack 取不到值。",
            "truth": "脚本层只暴露 e.msg。",
            "workaround": "需要更多信息就自己往上抛一层，把上下文拼进消息里。",
        },
        "status": "locked",
        "locked_by": ["cases/105_try_catch"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E24",
        "source": {"appendix": "E24", "line": 9111, "topic": "正则量词静默失败"},
        "category": "runtime_behavior",
        "doc": {
            "symptom": "\\d{3} 永远匹配失败，返回 False。",
            "truth": "{n} 量词没实现且静默失败；写文件时 \\n 会变成 \\r\\n（教材口径）。",
            "workaround": "教材口径：用重复字符类 \\d\\d\\d；做文本比对留意换行符。",
        },
        "status": "gap_silent",
        "locked_by": [],
        "observed": None,
        "notes": "ai/README 规格口径：正则未进语言规格；不要把 {n} 量词或正则行为写成 conformance 断言。",
    },
    {
        "id": "E25",
        "source": {"appendix": "E25", "line": 9119, "topic": "字符串 for 迭代"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "for c in \"abc\" 里的语句一次都没执行，len(\"abc\") 却是 3；退出码 0（教材口径）。",
            "truth": "教材称字符串迭代两条路答案不一样，默认路径拿到空。",
            "workaround": "下标循环 while i < len(s)，取 s[i] 或切片 s[i:i+1]；strsplit(s, \"\") 报 E1005 empty separator。",
        },
        "status": "historical_fixed",
        "locked_by": [],
        "observed": {
            "kind": "doc_record",
            "source": "ai/README.md 2026-12-14 记录",
            "current_behavior": "现行两后端都逐字符迭代（rt_iter_n / rt_iter_at），教材『静默 0 次』已滞后。",
        },
        "notes": "",
    },
    {
        "id": "E26",
        "source": {"appendix": "E26", "line": 9127, "topic": "方法 self 绑定"},
        "category": "stdout_semantics",
        "doc": {
            "symptom": "def add(self, a, b) 调用 c.add(1, 2) 解释器报需要 3 个参数；C 后端安静打出 2（教材口径，5.17.1 之前）。",
            "truth": "5.17.2 解析阶段统一把方法签名第 0 位 self/this/cls 摘掉，四个后端不再需要手动对齐。",
            "workaround": "升级 5.17.2；旧版本上始终写 a, b，别带 self。",
        },
        "status": "historical_fixed",
        "locked_by": ["cases/117_this_alias", "cases/137_new_and_super"],
        "observed": None,
        "notes": "",
    },
    {
        "id": "E27",
        "source": {"appendix": "E27", "line": 9135, "topic": "中文类名与 C 符号"},
        "category": "packaging_env",
        "doc": {
            "symptom": "class 计算器 解释器正常，impor build 到 C 那一步红出 stray '\\346' in program（教材口径）。",
            "truth": "C 后端曾按原样把中文标识符拼成 C 符号，C 编译器只认 ASCII；5.17.2 起非 ASCII 字符转成 _u<码点>_ 再拼符号。",
            "workaround": "旧版本上先用英文类名。",
        },
        "status": "historical_fixed",
        "locked_by": [],
        "observed": None,
        "notes": "现行非 ASCII 标识符转码未单独锁 conformance 用例。",
    },
]


def validate_locked_by():
    missing = []
    for it in ITEMS:
        for ref in it["locked_by"]:
            if ref.startswith(("cases/", "errors/")):
                flat = CONF / (ref + ".impor")
                packed = CONF / ref / "main.impor"
                if not (flat.exists() or packed.exists()):
                    missing.append((it["id"], ref))
    return missing


def main():
    by_status = {}
    for it in ITEMS:
        by_status[it["status"]] = by_status.get(it["status"], 0) + 1

    missing = validate_locked_by()
    doc = {
        "meta": {
            "schema_version": "1.0",
            "purpose": "Appendix E error museum as machine-readable conformance / AI-spec asset. "
                       "doc.* records the textbook claim; observed records the current-runtime fact; "
                       "locked_by points at the existing conformance case that pins current behaviour. "
                       "Assertions follow the current backend, never a stale textbook paragraph.",
            "division_of_labour": {
                "keywords": "ai/keywords.json -- keyword signature, status, workaround and per-chapter pitfalls.",
                "pitfalls": "conformance/pitfalls.json -- Appendix E 27 exhibits: current status, coverage mapping, observed runtime fact.",
            },
            "status_legend": {
                "locked": "existing conformance case pins current behaviour",
                "drift": "textbook claim disagrees with current backend; current behaviour wins",
                "historical_fixed": "historical gap fixed in the current release; no dedicated case",
                "gap_silent": "unimplemented or silently accepted; must NOT become an errors/ compile-rejection case",
                "guidance": "usage pattern with no independently reproducible assertion",
                "external_gate": "covered by a tests/ or other gate outside conformance",
                "split": "mixed status across sub-behaviours; see notes/observed",
            },
            "source": {"book": "Impor从入门到精通-高亮版.md", "appendix": "附录E 错误博物馆（二十七件展品）"},
            "verify": {
                "runner": "conformance/run_native.ps1 (check.bat); cases/ compare stdout to golden, errors/ compare rc and diagnostic substring",
                "probed_with": "impor/imporc.exe build; product exe run; Python 3.13 on Windows",
            },
        },
        "items": ITEMS,
        "coverage_summary": {"total": len(ITEMS), "by_status": by_status},
    }

    out = CONF / "pitfalls.json"
    out.write_text(json.dumps(doc, ensure_ascii=False, indent=2), encoding="utf-8")

    print(f"items={len(ITEMS)} by_status={by_status}")
    if missing:
        print("WARN locked_by refs missing on disk:", missing, flush=True)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
