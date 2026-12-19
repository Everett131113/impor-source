# Impor 语言缺陷清单（ImporWorkAI 开发中撞出来的）

这份清单只记**实测撞到过的**问题，每条都给最小复现和绕法。分两类：**静默错**（不报错但行为不对，最伤）和**报错但信息不到位**（能查出来，只是费劲）。环境：`Impor 5.17.3`，Windows，`python -m impor run`。

## 一、静默错（优先级最高）

### 1. `def __init` 少写一个尾下划线，构造函数静默失效

```impor
class A
    def __init(self, x)          // 少了一个 _
        set self.x = x

var a = new A(1)
print(a.x)                       // 实例无属性 x [E1006]
```

解析器不报错，把这个名字当普通方法收下；`new A(1)` 于是什么初始化都不做，直到第一次读属性才炸，而且报的是「无属性」而不是「构造函数签名错」，排查成本极高。库里 `EarlyStopping`、`Checkpoint` 两个类就这样从未初始化过。

- **绕法**：构造函数一律写全 `def __init__(self, ...)`；review 时 grep `def __init\b`。
- **建议**：`new C(...)` 时若无 `__init__` 但有形似名字（`__init`、`_init`、`__init_`），直接报错并提示拼写。

### 2. `export a b c` 一行多名字，只生效第一个

```impor
export foo bar baz      // 实际只有 foo 可见
```

导入方用 `bar` 报未定义，而这行本身完全合法。库内一度漏导出就是这样出现的。

- **绕法**：每个名字单独一行 `export x`。
- **建议**：要么支持多名字，要么这一行直接报错，不要只取第一个。

### 3. `new` 只认简单类名，不认带模块前缀的类

```impor
var t = new ai.Tensor([[...]])       // 不可用
var t = ai.from_flat(arr, 2, 3)      // 只能这样
```

类内 `new Conv1d(...)` 可以，跨模块 `new mod.Class(...)` 不行。于是对外 API 只能额外提供工厂函数（`ai.from_flat`、`ai.tensor`、`ai.rnn_batch`），库的构造写法被迫变复杂。

- **绕法**：跨模块一律用工厂，`new` 只在同模块内用。
- **建议**：支持限定名 `new mod.Class(...)`。

### 4. `zeros` / `ones` 收列表，传两个参数时报 E1099 且提示误导

```impor
core.ones([1, 32])    // 对
core.ones(1, 32)      // 报 E1099，提示和「形状」无关
```

形状参数是**列表**而不是可变参数，这跟 `tensor(rows)` 的直观写法打架；错误码给出的方向也偏。

- **绕法**：形状一律写成 `[r, c]`。
- **建议**：报错文案直接说「形状要用列表 `[行, 列]`」。

### 5. `param` 的 `grad` 初值是空数组，读之前必须先 `zero_grad()`

```impor
var p = ai.param([[1.0, 2.0]])
print(p.grad[0])      // 越界：grad 还是空数组
```

参数张量能正常前向、能 `backward()`，但**没跑过一次反向之前 `grad` 没有元素**。写自定义检查、手动改梯度时很容易踩。

- **绕法**：动 `grad` 之前先 `p.zero_grad()`（库里 `check_grad` 第一件事就是它）。
- **建议**：`param` 时按形状把 `grad` 填零。

## 二、报错但信息不到位

### 6. 断言失败不回显条件，只给行号和列号

```
运行错误: 第2622行 列1: AssertionError: 断言失败 [E1007]
```

函数被复用时，`第N行` 是**被调函数内部**的行，看不出是哪个 `assert`、更看不出是左右哪个操作数不合预期；只能回头数行。

- **建议**：附带断言表达式的源码文本，例如 `assert wih.rows == 4*hsz （wih.rows=4, 4*hsz=16）`。

### 7. 调用栈只给「函数名 + 一行行号」，不给每个栈帧自己的位置

```
调用栈（自顶向下）:
 -> lstm（第36行）
```

只出现一个栈帧、且这行是**调用点**，不是 `lstm` 内部出错的位置；多层嵌套时靠它无法定位。

- **建议**：每帧都打「函数名（定义在 X 行，从 Y 行调用）」。

### 8. 无默认参数，可选参数只能靠调用方写全或用分支模拟

库里大量 `def f(a, b, c, d)` 这种全必填签名，因为语言不支持 `def f(a, b=1)`。可选行为只能靠额外的重载函数（`rnn_layer` / `rnn_last` 本质就是这个）或函数体内 `if x == 0` 判哨兵值。

- **影响**：API 表面变宽（同一件事四五个工厂），且「不传」和「传 0」无法区分。
- **建议**：支持默认值与具名实参。

### 9. 数字不能直接拼字符串，`int` / `float` 不隐式转换

```impor
print("loss " + loss)          // 报错
print("loss " + to_str(loss))  // 对
```

`to_str` / `to_num` 全靠手动。写日志和报错信息时代码噪音很大（库里 `check(...)` 名字几乎都是字符串拼接出来的）。

- **建议**：字符串 `+` 遇到数字自动 `to_str`，至少给一条明确提示「请用 to_str」。

### 10. 属性链不能做左值

```impor
set self.opt.lr = 0.01     // 报错
set_lr(self.opt, 0.01)     // 只能这样
```

优化器的 `lr` 想改，就得为每个「深层字段」额外写 setter，库里的 `set_lr` 就是这么来的。

- **建议**：允许 `a.b.c = v`，或至少允许 `set a.b = v`。

### 11. 底层算子不一定在 `ai.` 命名空间

`ai.add_row`、`ai.ones`、`core.tanh_t` 这类，有的在 `ai.`、有的只在 `core.`，测试与用户代码得记住前缀，写错时报「未定义」而不是「这玩意在 core 里」。

- **绕法**：拿不准就用 `core.` 前缀。
- **建议**：`ai.` 做完整转发，或在未定义错误里提示「可能在 core 中」。

## 三、汇总

| # | 问题 | 类型 | 后果 | 现状（5.17.3） |
| --- | --- | --- | --- | --- |
| 1 | `def __init` 少下划线静默失效 | 静默错 | 构造函数不执行，报错指向错误方向 | **语言已修**：解析期报 E2099 并给改名建议 |
| 2 | 单行多名字 `export` 只认第一个 | 静默错 | 导入方莫名未定义 | **语言已修**：`export a b c` 三个都生效 |
| 3 | `new` 不认限定类名 | 静默不可用 | 被迫到处加工厂 | **语言已修**：`new ai.optim.Adam(...)` 可用 |
| 4 | `zeros/ones` 收列表，报错 E1099 误导 | 静默错 | 形状写错难查 | **已修**：`zeros(3, 4)` 与 `zeros([3, 4])` 都可用；再写错给一句白话提示 |
| 5 | `param.grad` 初值为空 | 静默错 | 读梯度越界 | **已修**：`param(...)` 的 grad 建好即全 0，`tensor(...)` 仍是空数组 |
| 6 | 断言失败不回显条件 | 信息不足 | 定位靠数行 | **已修**：解释器回显条件+两侧取值；产物回显条件 |
| 7 | 栈帧缺自身位置 | 信息不足 | 多层嵌套难定位 | **已修**：内联展开的调用也补帧，解释器/产物都打全 |
| 8 | 无默认参数 | 能力缺口 | API 表面膨胀 | **已修**：位置参数默认值（解释器语义定义；C 后端支持字面量默认值，否则编译期明确拒绝） |
| 9 | 无隐式数字转字符串 | 能力缺口 | 日志代码噪音大 | 保持显式；报错文案已写明「请用 to_str()」 |
| 10 | 属性链不可作左值 | 能力缺口 | 被迫写 setter | **已修**：`set a.b.c = v` / `set a.b[i] = v` |
| 11 | 底层算子命名空间不一致 | 一致性 | 前缀靠记 | **已修（库侧）**：`tools/gen_ai_ns.py` 生成 123 个转发，`ai.任意子模块函数` 直接可用 |

**如果只能改三处**：1（静默失效的构造函数）、6（断言回显条件）、2（`export` 单行多名字）。前两个直接决定排障成本，第三个是纯静默行为差异。—— 这三处 5.17.3 已全部落地，另有 #3、#7 顺带修掉。

**5.17.3 的落地位置**（便于回滚/复查）：

| 项 | 改动文件 | 关键实现 |
| --- | --- | --- |
| #2 | `impor/parser.py` `_parse_export` | 逗号循环之外，同一行下一个记号是标识符就继续吃 |
| #1 | `impor/parser.py` class 分支 + `impor/errors.py` | 类体扫出 `__init*` 且名字不等于 `__init__` 即抛 E2099；`ImporSyntaxError` 新增 `why` 字段 |
| #6 | 新增 `impor/assert_src.py` + `interpreter.visit_AssertNode` + `ctrans` 断言代码生成 | AST 反渲染成源码文本、挑纯表达式探针取值；产物侧只带条件文本 |
| #3 | `impor/parser.py` new 分支 + `interpreter._resolve_new_class` | 点号后跟标识符且整串后面紧跟 `(` 才并进类名，`new A.b`（无括号）语义不变 |
| #7 | `impor/interpreter.py` `_call` + `impor/inline.py` + `impor/ctrans.py` | 原生异常在本帧弹出前留快照；被内联的调用补一对 `rt_trace_push/pop` |

| #10 | `impor/parser.py` 的 `var/set` 分支 | 单层 `.attr` 换成循环：一路吃 `.名字` 与 `[下标]`，末尾落到 `AttrSet` / `IndexSet` |
| #8 | `impor/parser.py` `_parse_params` + `impor/interpreter.py` `Closure` + `impor/typecheck.py` + `impor/ctrans.py` | 解析记 `param_defaults`（顺序约束：必填不能跟在小尾巴后面）；`Closure.defaults` 在绑参后按位求值（可引用前面的参数）；类型检查按 `[形参-默认数, 形参]` 区间放行；C 后端只收字面量默认值，否则编译期拒绝 |
| #4 | `lib/iwa_core.impor` `shape_rc` + `zeros`/`ones`/`uniform` | 形状两写法都收；写错时 `assert 条件, "说明"` 给出白话提示 |
| #5 | `lib/iwa_core.impor` `param` | 设 `req` 的同时把 grad 填成 `arrfill(rows*cols, 0.0)` |
| #11 | 新增 `tools/gen_ai_ns.py` + 重写 `lib/imporworkai.impor` 的 auto-ns 块 | 扫描各 `iwa_*.impor` 顶层 def（跳过 `bw_*`/内部函数），生成转发 def + export；重复运行幂等，`--check` 可当门禁用 |
| 附带 | `impor/parser.py` assert 分支 + `ast_nodes.AssertNode.msg` + `interpreter.visit_AssertNode` + `ctrans` | 新增 `assert 条件, "说明"`；解释器说明在前、条件回显在后；产物侧只收字符串字面量说明 |
顺带修的跨后端/工程问题：

- 所有语法错误的 `hint` / `why` 在 CLI 渲染时被通用文案覆盖（`cli.py` 3 处 `render_diagnostic` 没传），已补。
- 产物里 `type(null)` 返回 `"null"`，解释器返回 `"NoneType"`，同一脚本换后端输出不同 → 统一为 `NoneType`（`c_runtime.c`）。
- `RecursionDeep` 与 `RecursionError` 共用 E1011，错误码表因此重复 → `RecursionDeep` 改用 **E1016**，`docs/errors.md` 补行与锚点。
- 产物断言失败只有「断言失败」，现在带条件文本（`rt_assert` 的 msg 由代码生成器拼好）。

> 注：本清单只覆盖 ImporWorkAI 开发过程中真实触发过的行为；未触发的语法区域不在此列，避免凭印象下结论。