# Impor 值语义规范（v1，2026-12-16）

这份文件回答一个问题：**`d[k]`、`a[i]`、函数传参、函数返回，拿到的到底是"那个东西"还是"它的副本"。**

它为什么必须有一份：`lib/std/bst` 的 AVL 旋转按标准写法写，在两套后端里都跑不过。
追下去发现不是算法错、也不是语法错，而是"读给别名、写做深拷贝"这个半吊子做法造成的
use-after-free 和快照复制。规范不定，后面每写一个容器库都会再撞一次。

本文只写**已经实测到的行为**和**据此定下的目标**，不写理想设计。

---

## 1. 今天的实际行为（实测，不是推测）

探针 `_lab/cov/sem1.impor`，两套后端各跑一次：

```impor
var d = {"k": 1}
var e = d
e["k"] = 99
print(d)              # 别名是否可见

var inner = {"n": 1}
var wrap = {"in": inner}
inner["n"] = 5
print(wrap)           # 嵌套是否共享

var dd = {"x": [1]}
var got = dd["x"]
got.append(2)
print(dd)             # 取出来再改，容器里是否变
```

| 探针 | 自举后端（`imporc build`） | 原生 VM（`imporc_core\build\imp.exe`） |
| --- | --- | --- |
| `e = d; e["k"] = 99` 后 `d` | `{'k': 99}` | `{'k': 99}` |
| `b = a; b[0] = 77` 后 `a` | `[77, 2, 3]` | `[77, 2, 3]` |
| `wrap = {"in": inner}` 后改 `inner` | `{'in': {'n': 1}}` ← **没跟着变** | `{'in': {'n': 5}}` ← 跟着变 |
| `got = dd["x"]; got.append(2)` | `{'x': [1, 2]}` | `{'x': [1, 2]}` |

**结论一：两套后端事实上都是引用语义**（赋值、下标、取出再改，都是同一份）。
**结论二：唯一的偏差在"字典字面量/写入"这一步** —— 自举后端 `rt_dict_set` 会
`rt_val_dup` 深拷贝一份再存（`impor/c_runtime.c`），于是嵌套那层的别名断了。

## 2. 于是有三条路，和为什么只能选一条

| 模型 | 含义 | 现在能不能落地 |
| --- | --- | --- |
| **A 引用语义**（Python / JS / Java 对象） | 赋值与下标都拿到同一份，改一处处处可见 | ✅ 两套后端已经 90% 是这样，只差把自举侧的深拷贝去掉 |
| B 值语义（C# struct / Go 数组） | 每次读都拿副本，改副本不影响原处 | ❌ 要把读、写、传参、返回、字面量五处全部改成深拷贝；每条样本多一次分配，P2 那条 12.5 µs/条的路径会直接翻倍 |
| C 半引用半值（现状） | 读给别名、写做深拷贝 | ❌ 已经证明会崩（bst）、会产生快照复制（旋转）、两后端还不一致 |

**决定：选 A，引用语义。** 理由是三条硬事实，不是偏好：

1. 两套后端**已经**在四个探针里三个表现成引用语义。选 B 等于把已经对的行为改错。
2. 自举后端每次 `d[k] = v` 都深拷贝（`rt_dict_set` 里的 `rt_val_dup`），
   而 `rt_dict_get` 返回槽里的裸指针 —— 这两件事放在一起就是
   「`var t = d[k]` 拿到裸指针 → `d[k] = 别的` 把旧值 free 掉 → `t` 悬垂」，
   即标准的 use-after-free。bst 的 `RuntimeError: 类型不可比较 [E1099]` 就是这么来的。
3. P2 的嵌入场景要求 10 µs 量级。值语义会在每次读容器时分配一次，
   这条线直接废掉。

## 3. 规范正文（选 A 之后，这就是契约）

> **V1** 字典与 list 是**引用类型**。变量、参数、返回值、容器元素里存的都是"指向同一个对象"的引用。
> **V2** `d[k] = v`、`a[i] = v` 存**引用**，不复制 `v`。之后改 `v`，容器里跟着变。
> **V3** `d[k]`、`d.get(k)`、`a[i]` 返回**引用**。之后改返回值，容器里跟着变。
> **V4** 容器字面量 `{...}`、`[...]` 每求值一次就**新建**一个对象；把已有变量放进字面量是存引用，不是复制。
> **V5** 字符串是**不可变值**，按内容比较，可以自由共享同一块内存（不受 V1–V4 影响）。
> **V6** 需要"独立一份"时必须显式复制，不得依赖隐式复制。当前没有 `copy()` 内建，
> 这是本规范留下的一个缺口，见 §5。
> **V7** 生命周期由 GC 负责。**任何"从槽里摘掉旧值就立刻 free"的做法都违规** ——
> 别的变量可能正引用它。
> **V8**（5.22 起）`bool` 是**独立类型**，不是 `int` 的子类型。`true` 与 `1` 不相等，
> 也不作为同一个字典键 / 集合元素。等值、容器查找（`count` / `index` / `in`）判的都是
> "类型相同且值相同"。算术与序比较暂时还允许 `bool` 混算（见 §8 的遗留项）。

### 3.1 这条规范下 bst 为什么就该通

AVL 旋转的标准写法是：

```impor
var x = y.get("l")   # x 与 y.l 是同一个对象
var t = x.get("r")   # t 与 x.r 是同一个对象
x.set("r", y)        # x.r 指向 y（引用）
y.set("l", t)        # y.l 指向 t（引用）
fix(y)
fix(x)
return x
```

按 V1–V4，`x.r = y` 存的是 y 的引用，`y.l = t` 存的是 t 的引用，四个指针正好转过来，
不需要复制、也不会产生重复节点。**现在的失败完全来自自举后端违反 V2/V3**：
`set` 复制了一份 y 的快照（此时 y 的 `l` 还指着旧的 x），于是 `x.r.l` 又指回一份 x，
打印出来就是 `[10, 20, 10, 20, 25, 40, ...]` 那种重复。

## 4. 落地清单：改哪几处、按什么顺序

规范是一句话，代码是五处。**必须一次性改完再跑 conformance**，否则中间态更难查。

| # | 位置 | 现在 | 按规范应改为 |
| --- | --- | --- | --- |
| 1 | `impor/c_runtime.c` `rt_dict_set` | `dup = rt_val_dup(v)` 后存 dup，并 `rt_val_free(旧值)` | 直接存 `v`，**不 dup、不 free** |
| 2 | 同上 `rt_arr_set` | 同上 | 同上 |
| 3 | 同上 `rt_dict_get` / `rt_dict_get_or` / `rt_arr_get` | 已经是返回槽内引用 | 保持不变（这是对的） |
| 4 | 同上 `rt_val_free` 的全部调用点 | 覆盖槽位时立刻 free 旧值 | 删除这些调用；Arr/字符串所有权交给 GC（`rt_gc_impl` 已经保守扫栈 + 根表） |
| 5 | 同上 字典/list 字面量构造 | 走 `rt_dict_set`，因此被深拷贝 | 随 #1/#2 自动变正确，无需单独改 |

改完必须过的验收：

1. `conformance\run_native.ps1` 仍 167/167 —— 其中若有 golden 依赖旧的复制行为，说明规范与既有用例冲突，必须先看是哪几条、逐条判定。
2. `_lab/cov/sem1.impor` 在**两套后端**上四行输出**逐字节一致**，且嵌套那行必须是 `{'in': {'n': 5}}`。
3. `lib/std/bst` 的 `demo()` 不再抛 E1099，且 `keys_of` 输出 `[10, 20, 25, 40, 50, 60, 70, 80]`（删 30 之后），无重复。
4. `lib/std` 带 demo 的 8 个模块仍全部通过（见 `docs/标准库-覆盖-20261216.md`）。

## 5. 已知缺口（规范承认，但这一版不解决）

- **没有显式复制**：V6 说"要独立一份就显式复制"，可现在没有 `copy()`。
  在补上之前，需要独立副本的代码只能自己重建（`{"k": d["k"], ...}`）。
  这是下一版规范必须补的第一项。
- **字符串驻留与 V5**：短串共享缓存（`RT_SSC`）与 V5 不冲突（字符串不可变），
  但如果将来加可变字符串，这条要重写。
- **V_OBJ（类实例）** 一直是引用语义、由运行时持有，不受本规范影响，但也没有回收承诺。
- **删除键**（`dict.remove`）只做槽位压缩、不 free 被摘掉的值 —— 这是 V7 的直接后果，
  不是偷懒。谁还记得要回收，交给 GC。

## 6. 这份规范管不到的地方

- 两套后端的**打印形态**（`True`/`true`、`nil`/`None`）不是语义问题，是表现问题，
  记在 `docs/后端一致表-20261216.md`，不写进本文件。
- 错误码与诊断文案记在 `docs/错误码契约-20261216.md`。
- 性能承诺不在本文件范围。

---

## 7　落地记录（2026-12-16，当天完成）

§4 那张表五处全部改完，一次跑完 conformance 才看结果（没有分步）。

| # | 位置 | 实际改动 |
| --- | --- | --- |
| 1 | `rt_dict_set` | 更新已有键：`d.a->items[i+1] = v`，不 dup、不 free；新增键：键仍 dup，值直接存 |
| 2 | `rt_arr_set` | `a.a->items[i] = c`，不 dup、不 free |
| 3 | `rt_dict_get` / `rt_dict_get_or` / `rt_arr_get` | **未改** —— 它们本来就返回槽内引用，是对的 |
| 4 | `rt_val_free` 的覆盖型调用点 | 删除（`rt_dict_set` 两处、`rt_arr_set` 一处） |
| 5 | 字典/list 字面量 | 随 #1/#2 自动正确，**未单独改** |
| 附 | `rt_objset`（对象字段） | 一并改成存引用、不 free —— 它原来也是 `free + dup`，属 V7 违规，且同样会把数组字段拍成快照 |

### 7.1 四条验收的实际数字

| 验收 | 结果 |
| --- | --- |
| `conformance\run_native.ps1` | **167 / 167**（没有一条 golden 依赖旧的复制行为） |
| `_lab/cov/sem1.impor` 两后端 | **逐字节一致**，嵌套行是 `{'in': {'n': 5}}` |
| `lib/std/bst` 的 `demo()` | 通过，10 项；删 30 后 `keys` = `[10, 20, 25, 40, 50, 60, 70, 80]`，**无重复** |
| `lib/std` 全部模块 | **41 总数 / 8 demo / 33 只加载 / 0 失败**（bst 由 fail 转 demo） |
| 自举固定点 | `776E98114D98FC9D37630774AC5B9EC0AAF8355CADD48DDD4F13A5761D3BB4E6`，2,899,456 字节；`-CleanPath` 下 G0 == G1 == G2 |

`conformance_sweep.py`（原生 VM 只编）仍 171 / 171 —— VM 侧没动。

### 7.2 落地时撞到的第 15 条缺陷（与本规范无关，但必须记）

bst 绿之前先崩了一次 `0xC0000005`。**不是语义问题**，是变量槽：

```impor
def f(n)
    if n > 0
        var t = 1
    t = 2          # 当 n > 0 为假时：var t 没执行，槽位没分配，赋值写到野指针
    return t
print(f(0))        # → 访问冲突
```

`f(1)`（分支执行）正常，`f(0)` 崩。这是编译器缺「槽位在函数入口统一分配」这一步：
`var` 把槽位分配挂在语句执行上，块没执行就没槽，后面的赋值就悬空。

`lib/std/bst.impor` 的 `range_query` 正好是这种写法（`var sub` 在第一个 `if` 里，
第二个 `if` 里直接 `sub = ...`），已改成"声明提到函数顶部"。**2026-12-17 复测：这一条已经修好**（同形 `f(0)` 现在两侧都打 2，不再访问冲突），下面记的是当时的现场。
应与 §3.10 的 `out2.c` 一起并入下一次固定点：正确做法是函数入口一次性分配全部局部槽。

### 7.3 这条规范的直接代价

- **覆盖写不再释放旧值**：`d[k] = v` 反复覆盖同一个键，旧值只能等 GC。
  长跑程序（每轮重写大字典）的内存曲线会变成锯齿，靠 `gc()` 或 `autogc` 兜。
  这是 V7 的必然结果，不是实现偷懒。
- **`copy()` 已有（2026-12-17，两侧同时落地）**，但**只做浅拷贝**：`list` / `dict` / `set`
  换一层新容器，里面的元素仍是原来那些引用；`str` / 数字 / `bool` / `nil` 不可变，
  原值返回。要真正的独立副本（连嵌套容器一起断开）仍然得自己递归重建——
  深拷贝这次没做，因为它的语义（对象图里有环怎么办、共享节点要不要保留共享）
  还没定，定了再落。
## 8 形参默认值（2026-12-17 落地，VM 侧）

这条写的是 v2 原生 VM（`imporc_core`）的现行行为，数字都是实跑：

- **语法**：`def f(a, b = 7)`。默认值只收**字面量**——数字、字符串、`true`/`false`/`nil`，
  以及带前置负号的数字；`def f(a = 1 + 2)` 直接编译失败，不给"部分求值"的余地。
- **位置**：带默认值的形参必须集中在尾部。判据是 `arity - ndefs` 起算，
  所以 `def f(a = 1, b)` 报错，`def f(a, b = 7)` 合法。
- **数量**：最多 8 个，超出报错。
- **求值时机**：**定义时求值一次**，结果进函数常量池（`defc[]` 存常量下标，
  GC 顺着常量池就能跟到，不必给函数对象加新的跟踪路径）。
  因为是字面量，定义时求值与调用点求值的结果一致。
- **生效的四条调用路径**（少一条就会静默拿到 nil）：
  1. 普通过程调用 `f(1)`；
  2. 方法调用 `obj.m()` / `super.m()`（实参是 `self + nargs`，偏移比普通调用多一格）；
  3. 模块函数 `mod.fn()`；
  4. 入口帧（`OP_CALL_METHOD` 里造实例跑 `__init__`、宿主的 `imp_vm_call_value`）。
- **闭包**：嵌套 `def` 现在会捕获外层局部变量与形参（生成 `OP_CLOSURE` + 捕获表），
  `def outer(base)` 里的 `def inner()` 读 `base` 拿到的是 100/1 这样的实参，
  不再当全局名报 `E1008`。没有捕获的 def 仍走更便宜的 `OP_BUILD_FUNC`。
- **已知不对称（2026-12-17 已收口）**：早先自举编译器只认顶层 `def` 的默认值，
  方法体和嵌套 def 里写 `=` 直接语法失败（`期望 ) 实际 =`）。第 ⑫ 代之后两侧覆盖面对齐：
  顶层直接调用、方法、`super`、闭包、以及"把函数赋给变量再少传参数"五条路都认默认值，
  证据是 `conformance/cases/005_default_param_scope.impor` 与 `tools/parity_probe.ps1`
  的 `method-default` / `closure-default` / `fvalue-default` 三条探针（两侧逐字相同）。

自举侧的实现口径与 VM 不同，这条差异不影响可见行为，但要知道：
**补值发生在被调函数的序言里，不是调用点**。运行库维护 `rt_argc`（这次真实传了几个实参），
`obj_call` / `rt_new` / `rt_supercall` / `rt_call` 四条入口把实参补齐到 16 槽，函数序言再写
`if (rt_argc <= k) args[k] = <字面量>;`。好处是"调用点不需要知道被调者是谁"——方法、
super、回调、函数值一次覆盖；代价是**形参上限 16 个**（超过就照旧报
`TypeError: 函数参数个数不匹配`），并且补值只认字面量（自举侧不过滤表达式，这点比 VM 宽）。


三条编译期诊断（都在 VM 侧，文案即契约）：

| 写法 | 实测输出 | 退出码 |
| --- | --- | --- |
| `def f(a = 1 + 2)` | `编译错误：第 1 行：默认值只支持字面量（数字、字符串、true/false/nil），不能写表达式` | 1 |
| `def f(a = 1, b)` | `编译错误：第 1 行：带默认值的形参必须放在最后` | 1 |
| 9 个带默认值的形参 | `编译错误：第 1 行：默认值最多 8 个` | 1 |

---

## 8　bool 是独立类型（5.22 定案）

§3 的 V8 不是新加的偏好，而是把一个已经存在的分歧收成一个口径：**`true == 1` 必须是 `False`**。

改动落在四个判断点上（细节与实测见 `docs/后端一致表-20261216.md` §12）：

| 判断点 | 作用范围 |
| --- | --- |
| `rt_key_eq` | 字典键、`in`、`count` / `index` / `remove` |
| `rt_val_eq` | `==` 的底层、容器整体比较 |
| `rt_cmp` 的 `==` / `!=` 分支 | 表达式里的 `==` / `!=` |
| VM `imp_v_equal` | VM 的容器查找与字典键 |

第四处是这次唯一改到 VM 的地方。**它本来就在自相矛盾**：VM 的 `==` 走 `vm_eq` 说
`true != 1`，但 `count` / `index` / `in` / 字典键走 `imp_v_equal`，而 `imp_v_equal`
开头写着"bool 当整数看待：True == 1"。于是同一个 `[1, true, 1, 0]`，VM 的
`count(true)` 给 `3`（把两个 `1` 也算上）、`index(true)` 给 `0`。删掉那段之后
两侧都是 `count(true) = 1`、`index(true) = 1`。

**遗留（规范承认，这一版不做）**：算术与序比较仍允许 bool 混算，且两侧还不一致——
`print(true + 1)` 自举 `2`、VM `E1099`；`print(true < 2)` 自举 `True`、VM `E1099`。
原因是 `rt_isnum` 是 `rt_add` / `rt_sub` / `rt_cmp_i` 的共同入口，`len`、集合、
字典键也都借它判断"是不是数字"，一次收紧会连带改掉一批行为，得单独排期。
在那之前，**不要写依赖 `true + 1` 的代码**：它在自举侧能跑，在 VM 侧是错误。

## 9 位运算与字节视图（5.23 定案）

### 9.1 口径

- 整数是 int64（超出走大整数），**位运算也在同一口径上**：`& | ^ ~ << >>` 的定义域与算术一致。
- `>>` 是**算术右移**（保号）：`-8 >> 1 == -4`。要看 32 位无符号位模式用 `u32hex(int(x))`，不要指望 `>>`。
- `<<` 的移位位数按低 6 位取（`n & 63`）。C 里移位量超过宽度是未定义行为，Impor 把它折算成确定的 0..63。
- 位运算操作数必须是整数；浮点、字符串、nil → `E1002 TypeError`，不做隐式截断。
- 两补数还原（`from_tc`）的符号位取在**容器最高位**，先判符号再裁高位零。实现里曾写反，导致 `4294967295 & 4294967295 == -1`。

### 9.2 为什么这次动它

`lib/std/crypto.impor` 的 SHA-256 是「原生重写」的第一块砖：`impor.lock` 每个包都要写哈希，语言自己算不出哈希时那个字段只是装饰。实测暴露三处：

1. VM 位运算强制 int32（`(int32_t)((uint32_t)…)`），`1 << 31` 得 `-2147483648`；
2. 自举侧（生成 C，`long long`）是 int64 —— 同一份脚本两个后端两个答案。parity 探针表里没有位运算，所以这个差异一直没被登记；
3. `strbyte(s, i)` 取的是「第 i 个**码位**的首字节」，不是第 i 个字节。`len()` 数码点、调用方按字节理解，于是 `hashx.bytes_of`、`crypto` 这类"按字节"的代码只对纯 ASCII 正确（"中文" 2 个码位、6 个字节）。

### 9.3 现在的接口

| 写法 | 语义 | 例 |
| --- | --- | --- |
| `strbyte(s, i)` | 第 i 个**码位**的首字节，越界 0 | `strbyte("中", 0) == 228` |
| `strbytes(s)` | 整串 **UTF-8 字节**列表（5.23 新增） | `strbytes("中文") == [228,184,173,230,150,135]` |
| `len(s)` | 码点数 | `len("中文") == 2` |
| `s[a:b]` | 按码点切片 | `"中文abc"[1:3] == "文a"` |

要字节流（摘要、编码、协议）用 `strbytes`；要字符用 `len` 和切片。`for i in len(s): strbyte(s, i)` 不是字节遍历，这次修掉的正是这种写法。

### 9.4 证据

| 项 | 结果 |
| --- | --- |
| SHA-256（空 / "abc" / "hello" / "中文"）与 HMAC-SHA256 | 5/5 与 Python `hashlib` 逐字节一致，两个后端一致 |
| 位运算一致性 | 新增 `bitops-64` 探针：`1<<31=2147483648`、`-1 & 4294967295=4294967295`、`2147483648>>1=1073741824`、`2 ^ 4294967295=4294967293`，两侧同 |
| UTF-8 字节视图 | 新增 `strbytes-utf8` 探针，两侧同 |
| 六道闸门 | 6/6 通过（conformance 70.3 s、parity 23 条在册差异 1、error_contract、AST 等价、固定点、账本） |
| 固定点 | 换代到第 ⑮ 代 `AFDCE0B82483…C205`，3,410,432 字节 |

## 10 args()：脚本参数契约（5.24 定案）

| 问题 | 定案 |
| --- | --- |
| `args()` 给什么 | 字符串列表，**只含真正的脚本参数**：`imp run tool.impor a b` → `["a","b"]` |
| 脚本路径在不在里面 | 不在。`argv[0]`（脚本或产物自己）永远不进列表 |
| 预算开关在不在里面 | 不在。`--max-steps/--max-ms/--max-mem/--max-out/--max-alloc` 由 CLI 先摘走 |
| 中文参数 | 按 UTF-8 交给脚本：Windows 的 CRT argv 是 ANSI 代码页，进入列表前做 CP_ACP→UTF-8 转换，否则中文参数在脚本里是乱码 |
| 没有参数 | 空列表 `[]`，`len(args()) == 0`，不是 nil |
| 宿主嵌入时 | 由宿主调 `imp_vm_set_args(argc, argv)` 决定；不给就是空列表 |

两套后端同一口径（`rt_args` / `BI_ARGS`），parity 探针 `args-empty` 在册。

实测（2026-12-18）：

| 场景 | 两后端输出 |
| --- | --- |
| `a.impor x y z` | `n=3` / `joined=x-y-z`（与 `sys.argv[1:]` 一致） |
| `a.impor` | `n=0` / `joined=` |
| `a.impor 中文 参数` | `n=2` / `joined=中文-参数`（不乱码） |
| `--max-steps 100000 a.impor only` | `n=1` / `joined=only` |

## 11 原生 VM 的外部接缝：通用 FFI（5.25 定案，取代 5.18 的 sqlite3 窄桥）

5.18 只开了一条按 `sqlite3_*` 函数名白名单的窄缝，够 `std/db` 跑，但 `std.mem`、`std.netbin`、
`std.image`、`std.zlib`、`std.socket` 在原生 VM 上全是"名字未定义"——标准库大半是死的，
"通用业务语言"就只是句口号。5.25 把它长成**通用 FFI**，与自举侧 `impor/c_runtime.c` 的
`rt_ffi_*` 同契约，不另立一套。

### 11.1 调用面（两套后端同名同签名，17 个内建）

| 内建 | 语义 | 返回 |
| --- | --- | --- |
| `ffi_open(path)` | 预加载一个库并返回句柄（句柄就是路径字符串本身，两侧一致）；不在白名单返回 nil 并设 E1099 | str / nil |
| `ffi_free(a)` | 释放一块受控缓冲区（尾部补位 O(1)）；句柄不认识返回 0 | int |
| `ffi_reset()` | 一次性释放全部受控缓冲区，返回释放块数 | int |
| `ffi_alloc(n)` / `ffi_alloc_str(s)` | 申请受控缓冲区（`alloc_str` 带 1 字节结尾 0），返回**真地址** | int |
| `ffi_buffer_size(a)` | 这块地址登记的大小；未登记报 E1099 | int |
| `ffi_read_i64` / `ffi_write_i64` / `ffi_read_f64` / `ffi_write_f64` / `ffi_read_str(at)` / `ffi_write_str` / `ffi_read_str_at` | 按地址+偏移读写，`off+len` 越过登记大小报 E1099 | 视函数 |
| `ffi_buffers()` | 已登记缓冲区数量（长跑排查用） | int |
| `ffi_call(lib, fn, args, ret[, argtypes[, cc]])` | 调白名单库里的符号，最多 6 个参数 | 按 `ret` |
| `mem_get8(addr)` / `mem_put8(addr, b)` | 读/写单字节（`std/mem` 的 `get8/put8` 走这里） | int |

### 11.2 类型口径（与自举侧逐字一致）

| 位置 | 合法值 | 为什么 |
| --- | --- | --- |
| 参数类型 | `int/addr/ptr/bool/void*`、`cstr/str/string`、`float/double/f64` | 不认识的类型名报 E1099 并列出全部合法名 |
| 整数与浮点混用 | **拒绝** | x64 下第 i 个参数走 RCX/RDX/R8/R9 还是 XMM(i) 由类型决定，纯 C 没有按掩码选寄存器的手段；自举侧只有编译期强类型包装才支持到 8 个 |
| 返回类型 | `void/none/null`；`int/i32/int32`（**32 位原型** + 符号扩展）；`int64/i64/long/ptr/addr`（64 位）；`float/double/f64`（double 原型）；`bool`；`cstr/str/string` | 按名字分档不是洁癖：按 64 位读 `int` 会把 RAX 高位残留当结果（`strlen("abc")` 曾返回 `0x7F62616000000003`）；`sqlite3_column_double` 必须用 double 原型，否则全是 0.0 |
| 调用约定 | x64 只有一种 | `"cdecl"` 被忽略，保留只为源码可读 |
| A→W 自动切换 | 函数名以 `A` 结尾、同名 `W` 能解析到时改调 W，`cstr` 参数从 UTF-8 转 UTF-16 | 否则中文路径打不开（`CreateFileW` 那条线） |

### 11.3 白名单：是"引用声明"，不是安全边界

- 内置 3 个名字：`winsqlite3.dll`、`sqlite3.dll`、`libsqlite3.so`（`std.db` 是自带数据层，不该让用户先写清单才能连库）。
- 其余按 `.impor/ffi_allow.json` 的 `allow` 数组，按 **basename 大小写不敏感** 比对（比自举侧的 `strstr` 子串匹配更严），依次在 `.impor/`、`../.impor/`、`../../.impor/`、`../../../.impor/` 找。
- 必须写清的事实：白名单只回答"这段脚本声明要用哪个库"，**不提供隔离**。库一旦被允许，脚本就能调它导出的任意符号——根清单里有 `ntdll.dll`，于是探针真的以 0 参数调了 `RtlGetVersion`，进程直接 `0xC0000005`。真正的不信任执行靠 `imp_embed` 的预算/截止/急停，加上库清单本身别乱开（见 `docs/威胁模型.md`）。

### 11.4 失败与收束

- 库未允许 / 符号不存在 / 类型不支持 / 参数混用：`set_rt_error(..., "E1099", ...)` + `return nil`，主循环在 `call_builtin` 后检查 `g_err` 当场收束，退出码 1，**不崩、不带着坏值继续算**。
- 缓冲区：上限 128 块（两侧一致）。**5.26 起可回收**：`ffi_free(addr)` 释放一块（尾部补位，O(1)），`ffi_reset()` 清空并返回块数。长跑（HTTP、图像批处理）不再把 128 格用光后只能抛错。
- `cstr` 返回值的读取：**必须按 64 位原型读**。5.25 的实现在 `ret=cstr` 分支里先用 `int` 原型调用、再把 `int` 强转指针，RAX 高 32 位被截掉，返回指针高位归零——`zlibVersion()`（版本号 `1.3.2`）当场 `0xC0000005`，`compress()` 有时能读、有时崩。这是"段错误时有时无"的真实来源之一，已改为用指针原型直读。

### 11.5 实测（2026-12-18，原生 VM，x64）

| 场景 | 结果 |
| --- | --- |
| `msvcrt.strlen("hello")` | `5`，`type=int` |
| `kernel32.VirtualAlloc(0,4096,12288,4)` | 返回真地址（`int64`），不是槽号 |
| `memset(p,65,4)` + `mem_get8(p)` | `65,65` |
| `ffi_alloc(16)` + `write_i64`/`read_i64` | 回读 `1234567890123`，`buffer_size=16` |
| `ffi_alloc_str("中文ab")` | size=9（中文 6 字节 + ab + 结尾 0），`read_str` 原样回读 |
| `msvcrt.sqrt(16.0)` | `4.0`（纯 double 参数 + double 返回） |
| `version.dll`（不在清单） | E1099 三段文案，exit 1，不崩 |
| `std.mem`：`alloc(64)`（VirtualAlloc 走 FFI） | 返回真地址，`get8`/`put8`/`move` 全通 |
| `std.netbin`：`startup` → `connect(127.0.0.1:18081)` → `send_text_fast("PING")` → `recv_some` | `n=9`，`recv=PONG:PING`，服务端确认 `server got: PING`，`close_sock`/`cleanup` 返回 0 |
| `bench/tasks/07_sqlite`（经通用 FFI + 根清单） | `3 2`，与自举侧一致 |

## 12 `for k in 字典`：取元素源按容器分派（5.18 已修）

曾经的 bug：`for v in seq` 在前端被降级成"`i` 从 0 到 `len(seq)`，每次取 `seq[i]`"。对列表和
字符串正确；对字典，`seq[0]` 是**查整数键 0**，查不到就返回 `nil`——循环体拿到 `nil`，不报错，
条数还是对的，所以从输出上看不出来。

修法不是改下标语义（`d[0]` 查整数键 0 是合法用法，不能动），而是在 for 的**取元素源**上分派：
新增一条指令 `OP_ITERKEYS`（栈顶变换，无操作数），在 `compile_for` 里紧跟"求值序列"之后发出。

| 容器 | `OP_ITERKEYS` 之后 | 后续 |
| --- | --- | --- |
| 字典 | 转成**键列表**（插入顺序，`imp_dict_iter` 的遍历序） | 长度 = 条目数，`[i]` 取第 i 个键 |
| 列表 / 字符串 / 集合 | 原样 | 长度与 `[i]` 语义不变 |

与自举侧 `rt_iter_keys(Val)` 完全同口径（dict → `rt_dict_keys`，其余原样），所以这不是"VM 自己
另立一套"，而是把 VM 对齐到早就正确的那个后端。

实测（2026-12-18，parity 探针 `forin-dict` 在册）：

| 场景 | 原生 VM | 自举侧 |
| --- | --- | --- |
| `for k in {"a":1,"b":2}` | `a` `b`，计数 2 | 同 |
| `for x in [10,20]` | `10` `20` | 同 |
| `for c in "中文"` | `中` `文`（按码点） | 同 |

仍然开着的相邻项（不在本次范围）：**集合字面量 `{7, 8}` 只有 VM 认**（既有账目 #23），
所以"集合的 for-in"在自举侧连构造都构造不出来；VM 侧对集合直接下标会干净报
"不支持下标操作"，不静默。

## 13 模块契约：原生 VM 上的 import / export（5.25 定案）

写这一节的原因：通用 FFI 接好以后去验收 `std.mem`，发现它一行都跑不起来。三个缺口叠在一起，
每一个都"看起来像脚本写错了"，实际是 VM 自己的问题。

### 13.1 三个缺口与修法

| 缺口 | 表现（实测） | 修法 |
| --- | --- | --- |
| 前端不认 `export` | `impor/std/*.impor` 每条 `export def alloc(n)` 在模块加载时抛 `E1008 名字未定义：export`；`export alloc` 名单式写法同样 | `compile_stmt` 把 `export` 当修饰词：后面是 `def/var/const/class`（或 `readonly/static`）就原样递归解析；后面是单个名字且紧接语句结束就是名单式导出，整行跳过。导出语义按"模块顶层全都可见"实现，与 self-host 一致 |
| 模块搜索根没有 `impor/` | `import std.mem` 只找 `lib/std/`，那里没有 `mem.impor`，于是落到"std 是保留命名空间 → 空表"，`mem.alloc` 报 `E1006 dict 没有方法 'alloc'` | 搜索根加 `impor/std/`、`impor/`（以及 `../` 两级），顺序：脚本目录 → `lib/std/` → `impor/std/` → `lib/` → `impor/` |
| import 吞掉模块的错误 | 模块主体运行时出错，"半张空表"照样返回，主程序继续跑，后面每个名字都变成 `E1010 模块里没有 xxx`，真原因被埋掉 | `vm_execute(mf,...)` 之后检查 `g_err`，有错原样抛出；同时给第二条 `call_builtin` 路径补上 `if (g_err[0]) goto vm_error;`（第一条路径早就有） |

### 13.2 错误只打印一次

同一个错以前会被打三遍（内层 `vm_execute` 的收束、外层收束、CLI 收尾）。现在加
`g_err_reported` 标志：`report_err` 同一错误只印一次，`set_err`/`set_rt_error` 设新错时复位，
`imp_vm_error_reported()` 供 CLI/宿主查询，CLI 收尾不再重复刷四段文案。

实测：`import badmod`（模块体内 `undefined_name + 1`）→ 只输出 4 行（原因 + 为什么 + 修复 + 文档），
主程序不再执行 import 之后的语句，退出码 1。

### 13.3 现状（2026-12-18 实测）

| 脚本 | 原生 VM |
| --- | --- |
| `import mymod as m`，模块内 `export def f` / `def g` / `var k` | `"f" in m` / `"g" in m` / `"k" in m` 全 True |
| `import std.mem as mem` → `mem.alloc(64)` | 返回真地址（VirtualAlloc），`get8/put8/move` 全通 |
| `import std.netbin as nb` | `startup()`→0，`connect/send/recv/close_sock/cleanup` 全通，TCP 回环拿到 `PONG:PING` |
| `import badmod`（模块体运行时报错） | 原错一次、exit 1、后续语句不执行 |

仍然开着的相邻项：`import std.xxx` 若模块不存在，仍然按"std 是保留命名空间"给一张空表（与自举侧同口径），
但**报错位置已经修好**：空表里带一个 `__module_missing__` 记号，第一次访问它的成员/方法时
直接报 **E1015 ModuleNotFound** 并点名模块，而不是让用户看到"dict 没有方法 'compress'"。

| 场景 | 现在（5.26） | 以前（5.25） |
| --- | --- | --- |
| `import std.nosuch as x` + `x.hello()` | `ModuleNotFound: 模块 'std/nosuch' 没有文件，因此没有方法 'hello' [E1015]` | `AttributeError: dict 没有方法 'hello' [E1006]` |
| `var d = {"a":1}` + `d.nope()` | 仍是 `E1006`（真·拼错方法，不变） | 同 |

## 14 bool 与名字作用域：两条 5.26 口径

### 14.1 bool 不参与算术（两侧一致）

8 章定了"bool 是独立类型，`true == 1` 为 `False`"。这条一落地，`true + 1` 就没有合法答案了：
允许它等于 2，等于承认 bool 是 int 的子类型，和 `true == 1` 为 False 自相矛盾。

| 表达式 | 5.25 原生 VM | 5.25 自举 | 5.26 两侧一致 |
| --- | --- | --- | --- |
| `true + 1` | `2` | `2` | E1002（算术不接受 bool） |
| `true < 2` | E1099 | `True` | E1099（两侧都拒） |
| `true < false` | E1099 | `False`（0<0） | E1099（bool 之间也不比大小） |
| `true == 1` | `False` | `False` | `False`（不变） |
| `not true` / `true and false` | 正常 | 正常 | 正常 |
| `int(true)` | `1` | `1` | `1`（显式转换才是合法出口） |

落地位置：VM 侧在 `ARITH` / `ARITH_FAST` / `BIN_FAST` 三个宏入口统一拦截（一处拒绝，
七个算术指令全覆盖）；自举侧在 `rt_add/rt_sub/rt_mul/rt_div/rt_mod/rt_neg` 开头拦，
`rt_cmp_i` 对涉及 bool 的一律返回 `-2`（不可比较）。**改 `c_runtime.c` 就必须换代** ——
这一条把固定点推到第 ⑯ 代。

### 14.2 `set` 写的是"已存在的绑定"，不是"造一个局部变量"

原生 VM 曾经这样：函数体里 `set x = v`，如果 `x` 不在局部表里，就**静默**声明一个局部变量。
于是模块级 `var __ready = false` 被 `set __ready = ...` 写到了函数自己的帧里，外面读到的
永远是旧值 —— `std/image` 的 `ready()` 就是这样一直返回 `False`，没有任何报错。

| 位置 | 现在（5.26） |
| --- | --- |
| 局部变量 / 形参 | 写局部槽（不变） |
| 顶层（脚本或模块的顶层） | 写全局表 / 模块字典，并登记为全局名 |
| 函数体里、名字还没有任何绑定 | **写全局表 / 模块字典**（与自举侧一致：它同样把这种名字建在模块作用域），绝不造一个只在函数内活着的临时量 |

这条修好之后 `std.image` 才第一次真正可用：`load` → `size {4,3}` → 三个像素
（含 alpha=128）→ `save_png` 落盘 112 字节 → `close`，全绿。

### 14.3 另外两处顺手对齐

- **`!` 取反**：`std/image.impor` 里写的是 `if !fileexists(path)`，原生前端原来直接报
  "单独的 '!'（取反请写 not）"。现在词法层把 `!` 直接翻译成 `not`，两条写法完全等价（不是语法糖分叉）。
- **内建别名表**（只收语义完全等价的 8 条）：`fileexists→file_exists`、`fileread→read_file`、
  `filewrite→write_file`、`filesize→file_size`、`json_decode→json_parse`、`json_encode→json_dump`、
  `type_of→type`、`gc→gc_collect`。单位不同的（`sleep` 秒 vs `sleep_ms` 毫秒）与需要真实现的
  （线程/原子/进程）**不进这张表** —— 宁可报"名字未定义"，也不要看起来能跑、结果算错。
  别名同时注入模块表，因为模块函数里的 `LOAD_GLOBAL` 只认模块表（刻意不回退主程序全局）。

### 14.4 std.image 与 std.zlib 的实测（2026-12-18，原生 VM，x64）

| 场景 | 结果 |
| --- | --- |
| `std.image`：`load("_lab/tiny.png")`（4×3 PNG） | `h=1`，`size={'width': 4, 'height': 3}` |
| 三个像素 | `[255,0,0,255]` / `[0,255,0,255]` / `[0,0,255,128]`（alpha 128 原样） |
| `save_png` / `close` | `True` / `True`，输出文件 112 字节 |
| `bindings/zlib`：`load(shim, zlib1.dll)` / `version()` | `True` / `1.3.2` |
| `crc32("hello")` | `907060870`（0x3610A686，与标准值一致） |
| `compress("hello hello hello hello")` → `uncompress` | 16 进制串 32 字符，解压原样还原 |

`bindings/zlib/zlib_bind.impor` 原来四个 `export def` 都缺花括号（自举报"已生成"、没检查就过了），
本次一并补齐；这也是"两套后端一致"闸门存在的意义之一：一个后端沉默地接受坏语法，另一个后端会炸。
## 15 内建扩展包：五组 44 个（5.27 定案）

自举侧有 285 个内建名，原生 VM 主表只有 101 个。这一个节定的是「补进来的名字各自什么口径」，
以及三条**不能照名字猜**的动词。

### 15.1 名单

| 组 | 名字 |
| --- | --- |
| 文件（6） | `exedir` `filecat` `filelines` `filelist` `filemkdir` `filemv` |
| 字符串（10） | `strcount` `strend` `strfind` `strftime` `strjoin` `strlines` `strpad` `strreplace` `strsplit` `strstart` |
| 数组（10） | `arrappend` `arrcount` `arrdup` `arrfill` `arrfind` `arrinsert` `arrpop` `arrremove` `arrrev` `arrsort` |
| 随机（11） | `choice` `choices` `gauss` `randi` `randint` `random` `randrange` `randstr` `sample` `seed` `shuffle` |
| 时间（7） | `clock` `cpu_count` `ctime` `monotonic` `now` `sleep` `time` |

两条后端对这 44 个名字的输出逐行一致（`_lab\bi_pack.impor`，46 行，差异 0）。

### 15.2 原地 vs 返回新值（最容易写错的一组）

| 名字 | 是否改原数组 | 返回值 |
| --- | --- | --- |
| `arrappend` | 是 | 数组本身 |
| `arrpop` | 是 | 弹出的元素（空数组 → nil） |
| `arrsort` | **是** | **none** |
| `shuffle` | **是** | **none** |
| `arrdup` `arrrev` `arrsort` 之外的转换类 | 否 | 新数组 |
| `arrinsert` `arrremove` | 否 | 新数组 |
| `arrfill` | 否 | 长度为 n 的新数组 |

`arrsort` / `shuffle` 返回 none 不是随手定的：自举侧把这两个名字分别接到
`rt_arrsort_inplace` 与 random 模块的 `*out = v_null()`。要「排完还想拿数组」，先 `arrdup` 再排。

### 15.3 三处文本/编码口径

- `filecat` / `filelines` 按**文本模式**读：Windows 上 CRLF 归一成 LF，与自举一致。
  需要原始字节用 `strbytes` / `atob` 那条路，不要用 `filecat`。
- `strfind(s, sub[, start])` 的 `start` 与返回值都是**字符**下标（码点），不是字节下标。
  `strfind("ohmyabc", "abc")` → 4。
- `strpad(s, width[, ch])` 只做**左**填充，宽度按字符数算，不右对齐。

### 15.4 同名不同义：不进内建包

`randn` 与 `rand_uniform` 在自举侧属于 `std.imporai`（`randn(shape)` 按形状建正态张量），
不是 numpy 的标量随机数。原生 VM 不提供这两个名字 —— 缺一个函数，好过把 AI 模块的语义偷换成随机数。
需要标量正态用 `gauss(mu, sigma)`。