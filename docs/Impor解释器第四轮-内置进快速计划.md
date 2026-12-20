# Impor 解释器第四轮：常用内置函数接进快速计划（5.17.9）

日期：2026-12-05　范围：`impor/interpreter.py` 一个文件（外加两个差分/基准工具）
前提：**功能一个字不改**，只改「怎么算得快」。

---

## 一、这一轮解决的是什么

上一轮把 `for … in range()`、表达式里的调用、多语句函数、`if`、数组下标都送进了快速计划和 C 虚拟机，但**内置函数一次都没进过**。

原因很简单：`_plan_expr` 只认「callee 是一个全局用户函数」。循环体里只要出现一次 `len(s)`、`str(i)`、`int(x)`，整圈就被判成「不支持」，退回逐节点树遍历。

实测（5000 圈，扣掉固定开销）：

| 形状 | 改前 | 说明 |
|---|---|---|
| `n = n + len(s)` | 14.3 µs / 圈 | 纯算术只要 85 ns，慢 160 倍 |
| `t = str(i)` | 10.6 µs / 圈 | 同上 |
| `n = n + int("12")` | 15.4 µs / 圈 | 同上 |
| `for i in range(n) { t = str(i) }` | 15.4 µs / 圈 | 连 `for` 的加速一起失效 |

## 二、怎么做的

### 1. 白名单：只放「纯函数」进去

```python
_FB_ARITY = {"len": (1,), "str": (1,), "int": (1,), "float": (1,),
             "abs": (1,), "ord": (1,), "chr": (1,)}
```

`range` / `print` / `input` 这类有副作用或返回迭代器的一律不进。

### 2. 不重写语义，直接调真正的那个内置

生成的代码里调的不是「另写一份等价实现」，而是 `_plan_globals()` 绑定进去的**真身**：

```
try:
    _b0 = _fb_len(_v2)
except ImporException as _e:
    if not _e.lineno:
        _e.lineno = 4
        _e.col = _e.col or 24
    raise
except Exception as _e:
    raise wrap_py_error(_e, 4, 24, 'c.impor')
```

三件事保证与树遍历**逐字一致**：

- 报错文案与行号列号取自调用点，不是循环头；
- 内置自己抛的 `ImporException` 没带行号时，在调用点补上（照抄 `visit_Call` 的 `if not e.lineno` 分支）；
- 用户 `var len = 5` 或 `def len(x)` 覆盖了同名时，`_fb_resolve` 返回 `None`，整条语句直接回落树遍历，不抢跑。

### 3. `len` / `str` 直接内联成宿主调用

这两个与宿主同名内置**语义完全一致**（`builtin_len` 就是 `len` 加错误包装，`builtin_to_str` 就是 `str`），所以生成的代码里写 `len(x)` / `str(x)`，少压一层 Python 帧：

```
_b0 = len(_v2)        # 而不是 _fb_len(_v2)
```

`int` / `abs` / `ord` / `chr` 有 Impor 自己的兜底语义（`int("abc")` 返回 0、`abs("-3")` 走 float），必须调真身。

### 4. 修掉一个真 bug：`for` 的计划闸门要求变量全是 int

`visit_For` 的准入条件里写着 `all(type(store[v]) is int for v in req)`——`req` 里有 `s`（字符串）或 `t`（字符串）时整圈作废。`t = str(i)` 循环变量 `t` 一开始就是 `""`，于是 `for` 版怎么测都是 4.9 µs。

改成与 `while` 同一套判断：变量全是 int 才用「省掉类型闸门」的快版，有字符串/浮点参与就用带闸门的版本。

### 5. 顺手补齐：`字符串 + 数字` 的报错文案

计划里 `+` 直接编译成宿主加法，`n + "2"` 抛的是 Python 自己的
`unsupported operand type(s) for +: 'int' and 'str'`，行号还是循环头；
树遍历抛的是 `不能将字符串与数字相加（请用 to_str() 显式转换）`，行号是加法本身。
这是上一轮就存在的洞，这轮一起补掉：

```
try:
    _t0 = _v1 + 1
except TypeError:
    raise ImporException('TypeError', '不能将字符串与数字相加（请用 to_str() 显式转换）', 3, col=21)
```

CPython 3.11 的 `try` 在不抛异常时**不花钱**，所以纯整数循环不受影响。

### 6. `min` / `max` 从名单里撤掉

它们靠 `key=float` 比较、并把**任意一个实参原样返回**（`min("2", 10)` 返回字符串 `"2"`），一参与 `+` 就会在计划里炸出与树遍历不同的文案。收益又远小于 `len`/`str`，索性留在树遍历。

### 7. 新增调试开关 `IMPOR_DUMP_PLAN=1`

把生成的快速计划源码打到 stderr。这轮定位「为什么编进去了还是慢」全靠它（一眼看出 `for` 版计划里明明是 `_b0 = str(_v0)`，但门槛没放行）。

---

## 三、实测结果（同进程、扣固定开销、取最小值）

计划版跑 20 万圈，树遍历版跑 2 万圈，每次先测一遍「不循环的同形程序」拿固定开销再从总时间减掉，避免把解析+建解释器的几毫秒摊成 ns。

| 形状 | 改前（树遍历） | 现在（计划） | 加速 |
|---|---|---|---|
| `n = n + len(s)` | 11.6 µs | **301 ns** | 39× |
| `t = str(i)` | 9.8 µs | **248 ns** | 40× |
| `for i in range(n) { t = str(i) }` | 4.5 µs | **249 ns** | 18× |
| `for i in range(n) { n = n + len(s) }` | 6.4 µs | **293 ns** | 22× |
| `n = n + int("12")` | 13.7 µs | **1.04 µs** | 13× |
| `n = n + abs(0 - 3)` | 13.3 µs | **465 ns** | 29× |
| `n = n + ord("A")` | 12.3 µs | **540 ns** | 23× |
| `n = n + len(chr(65))` | 14.4 µs | **611 ns** | 24× |
| `n = n + len(str(n))`（嵌套） | 14.4 µs | **485 ns** | 30× |
| `s = s + str(i)`（5000 圈口径） | 12.0 µs | **1.22 µs** | 9.9× |

和大盘对照：纯算术基线仍是 C 虚拟机的 **2 ns / 圈**，未受影响。

- 整份基准（三段）：中位 **5.3 ms**（算术 1.1 / 调用 0.4 / 字符串 4.1）
- 四层阶梯：L0 3049.5 ms → L3 **4.0 ms**（758×）
- 运行首行：58.5 ms（基线 64.5，-9.3%）
- 其余面板指标全部在阈值内（`bench_regress --tol 60`：全部在阈值内）

`int("12")` 只快 13 倍，因为它的语义就是 `int(float(str(v).strip()))`——真的去解析一遍浮点，这是语义地板，不是实现问题。
`s = s + str(i)` 只快 10 倍，因为大头是字符串每次拼接都要整段复制（5000 圈时长度已上万），同样接近语义地板。

---

## 四、回归

新增 `tools\_diff_builtins.py`（64 例）覆盖：9 个内置的正常值、参数个数错、类型错、空参、越界、被用户变量/函数覆盖、循环外位置、报错行号列号、`int64` 溢出闸门、`字符串 + 数字` 三种顺序。

| 套件 | 结果 |
|---|---|
| `tools\_diff_builtins.py` | 0 差异 / 64 |
| `tools\_diff_r3.py` | 0 差异 / 41 |
| `tools\_diff_range.py` | 0 差异 / 21 |
| `tools\_diff_fast.py` | 0 差异 / 19 |
| `tools\_diff_default.py` | 0 差异 / 7 |
| `IMPOR_EDITOR_SMOKE=1 python -m impor.editor` | SMOKE PASS（6 项） |

差分做法没变：同一份源码跑两遍，一遍放开全部快速计划，一遍把 `_fast_while` / `_fast_for` / `_fast_def` / `_vm_try` 全换成空实现（纯树遍历），逐字比对打印内容与异常四要素（name / msg / lineno / col）。

这轮差分抓出的三个真问题都被上面的第 2、5、6 条修掉了：`ord("")` / `chr(越界)` 的报错位置原先丢成 `0|0`、`min("2", 10)` 参与加法时文案不同、`n + "2"` 文案不同。

---

## 五、复验命令

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
$py = "D:\编程软件\python3.11\python.exe"

# 差分（全 0 才算过）
& $py tools\_diff_builtins.py
& $py tools\_diff_r3.py
& $py tools\_diff_range.py
& $py tools\_diff_fast.py
& $py tools\_diff_default.py

# 基准
& $py tools\_bench_builtins.py          # 内置形状的单圈 ns 与加速倍数
& $py tools\_interp_speed.py 9          # 整份基准三段
& $py tools\_interp_ladder.py           # 四层阶梯

# 想看清某段代码被编成了什么
$env:IMPOR_DUMP_PLAN="1"
& $py -m impor run 你的脚本.impor
```

---

## 六、顺带测到的东西（下一条的入口）

`python -X importtime -m impor run hi.impor` 的启动分布（毫秒，累计）：

| 项 | 累计 |
|---|---|
| `site`（解释器自身） | 237 |
| `__editable___impor_lang_2_0_0_finder` | **190** |
| `impor.stability` | 78 |
| `impor.observability` | 59 |
| `shutil` / `tempfile` | 47 / 37 |
| `subprocess` | 35 |
| `impor.interpreter` | 33 |
| `json` | 31 |

第 2 条里那 190 ms 不是 Impor 的代码，是 `pip install -e` 留下的可编辑安装钩子（每次启动都要跑一遍 `pathlib` 去找包）。真正属于 Impor 自身的大约 150~200 ms，靠懒 import 还能再压一半左右。

---

## 七、下一批（用户点名过的顺序）

1. ~~常用内置进快速计划~~ —— 本轮完成
2. 命令行懒 import：把 `observability` / `stability` / `shutil` / `subprocess` / `json` 挪进真正用到的函数里
3. 数组进原生：`fastnat` 现在见 `LOAD`/`STORE` 就返回 `None`，数组循环还是 5.8 ms 级
4. 字符串拼接进计划：现在 3.7 ms 级，大头是内容复制，能做到的只是省掉解释器那层
5. 输出面板重绘剩余 22~30 ms

`_fast_globals` 这一套绑定方式可以照抄到第 4 条：把 `to_str` / `strcat` 之类也绑进去，不必另写语义。