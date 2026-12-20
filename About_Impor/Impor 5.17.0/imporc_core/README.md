# imporc_core —— ImporC 核心（C 语言实现的新核心）

目标：把 Impor 的核心从「Python 解释器 + 生成 C」改造成「C 核心 + C 后端」，
核心 C 代码规模对齐 CPython（手写约 35 万行 / 含生成约 50 万行）。

当前状态：**P0 + P1 + P1.5 + P2 全部完成，八套测试全绿**（含 C 侧字节码 VM 与 C 侧前端）。

---

## 已经能跑的东西

| 模块 | 文件 | 说明 |
| --- | --- | --- |
| Unicode 数据表 | `src/ucd/ucd_tables.c`（生成，23.6 万行） | Unicode 15.1.0，210360 条码位记录 |
| Unicode 运行时 | `src/core/imp_unicode.c` | UTF-8 编解码、类别/ccc/bidi/宽度、大小写、全量折叠、NFC/NFD/NFKC/NFKD、字符名 |
| 哈希 | `src/core/imp_hash.c` | FNV-1a 64（带种子）、splitmix64 整数哈希、djb2、sdbm、murmur3、CRC-32 |
| 有序字典 | `src/core/imp_dict.c` | 开放寻址 + 插入序（Python 3.7 语义），墓碑压实 |
| 字节缓冲 | `src/core/imp_buf.c` | 摊还 O(1) 拼接、按码位切片、自实现 printf（不依赖 locale） |
| 动态数组 | `src/core/imp_list.c` | 64 位元素、切片、查找、排序 |
| 池化分配器 | `src/core/imp_alloc.c` | 14 档 size class + 空闲链 + 64KB chunk，分配/回收都是 O(1) |
| 值表示 | `src/core/imp_value.h` | NaN-boxing，一个值固定 8 字节；int32/double 不碰堆；溢出走大整数钩子 |
| 分代标记清扫 GC | `src/core/imp_gc.c` | 年轻代/老年代双链表 + 指针哈希脏集 + 写屏障，minor/major 双入口 |
| 对象层 | `src/core/imp_obj.c` | str / list / dict / set / 大整数五种堆对象，带 trace / release 回调 |
| 大整数 | `src/core/imp_int.c` | 32 位 limb 任意精度，Knuth D 除法、平方-乘幂、无限宽二补码位运算 |
| 集合 | `src/core/imp_set.c` | 开放寻址、值语义（1 == 1.0 == True）、墓碑删除 |
| 字节码 | `src/core/imp_code.c` | 46 条指令、常量池、行号表、反汇编 |
| 虚拟机 | `src/core/imp_vm.c` | 计算 goto 派发、原地传参（形参就是局部槽）、整数特化快路径、GC 安全点 |
| 词法+语法+编译 | `src/core/imp_parse.c` | 递归下降直发字节码，无 AST；缩进块（INDENT/DEDENT）、`elif`、`set`、复合赋值、类型注解、`in`、字典/集合字面量 |
| 命令行 | `src/cli/imp.c` | `build\imp.exe <脚本.impor>`；`-c` 只编译（批量语法检查）、`-s` 出字节码体量 |

### P3 完成：167/167 官方用例全部通过

```
python -X utf8 tools\conformance_sweep.py
→ 总计 167 个，编过 167 个，失败 0 个
```

P3 收官时补齐的东西（每一项都是真跑通的字节码，不是跳过去）：

| 语法 | 落点 |
| --- | --- |
| `class` / `struct` / `new` / `self` / `this` / `super` | 类对象 + 实例字段字典 + 方法表，`L_NEW` 支持 struct 语义按字段序吃实参 |
| `enum` / `switch` / `match` / `case` / `default` | 枚举编成「成员全整数的类」，match 编成 if/elif 链 |
| `interface` / `abstract` / `implements` | 空成员表的类，体内 `def` 声明整块跳过 |
| `try` / `catch`（类型化、无类型、`catch (e)`）/ `finally` / `raise` / `exception` | `OP_TRY`/`OP_END_TRY`/`OP_THROW`/`OP_INSTANCE_OF` + `TryFrame` 栈，异常可跨帧、可穿多层 |
| `with ... as ...` / `__enter__` / `__exit__` / `close` | 新增 `OP_WITH_ENTER` / `OP_WITH_EXIT` 两条指令，收尾全交给 VM，前端不摆栈 |
| `lambda` / 闭包 / `map` / `filter` | 按值捕获，三层嵌套可用；`OP_CLOSURE` + upvals |

`with` 里 `return` 也会补收尾（`Comp.withs[]` 记录活跃上下文对象，`return` 前倒序调 `WITH_EXIT`），
`early()` 里的 `close a` 就是这么出来的。

### P3 早期进展：连真正的 Impor 源码都能编

前端已经不再只认「花括号玩具子集」了。现在能编的写法：

```
def ann_is_float(name: str) -> bool      # 参数注解 + 返回类型注解
    if len(name) == 0
        return false                     # 缩进块，没有冒号没有花括号
    elif strfind(ganns, name) >= 0       # elif 链
        return true
    return false

set total = 0                            # set 语句（自举源码里出现 1485 次）
total += 1                               # 复合赋值 += -= *= /= %= **=
if 2 in [1, 2, 3] and "ell" in "hello"   # in / not in
    print({"x": 1}, {1, 2})              # 字典字面量、集合字面量
```

三组硬指标：

| 指标 | 数字 |
| --- | --- |
| `bootstrap\imporc.impor`（7309 行自举编译器） | **整份编过**：9054 字节字节码、1170 个常量 |
| `conformance\cases` + `tests\sys` 共 167 个官方用例 | **编过 167 个（100%）** |
| 花括号老写法 | 全部保留可用，`test_vm` 263 项断言不变 |

P3 已无缺口：`class` / `new` / `self` / `super` / `try-catch-finally` / `switch-match` / `struct` /
`enum` / `interface` / `with` / `lambda` 全部落地，见上面的表。剩下的只有 `import` 模块加载（P4 做）。

一次性复跑一致性扫描：

```
python -X utf8 tools\conformance_sweep.py
```

自测结果（`.\build.ps1`，tcc 编译，八套测试共 **263 项断言全通过**）：

```
test_unicode   210360 条码位记录，UTF-8 往返 1112064 个码位，归一化/宽度/字符名
test_dict      哈希标准向量全对，20 万插入 / 10 万删除 / 墓碑压实
test_buf_list  20 万次追加后 cap=262144（线性 realloc 会是 200001）
test_gc        根保活 / 无根回收 / 环形垃圾 / 老列表持年轻串跨多轮回收 / 堆自洽
test_str       码位视图 28 项，2 万个带表字符串回收
test_int       2^1000、100!、3000 组随机 divmod 对拍、位运算、GC 持有 51 项
test_set       值语义、2^40 精确对拍、20 万增删 + 10 万查询 38 项
test_vm        46 条指令、函数/递归/闭包槽、字符串与列表下标、整数溢出升大整数、GC 压力（6.5 万次调用 / 1001 层深）
test_indent    缩进块 8 组：递归、elif 链、嵌套 while、for+continue、EOF 自动收尾、字符串返回、花括号兼容、else 内嵌套
```

## 实测性能（QPC 计时，本机 AMD 平台）

| 项目 | imporc_core | 对照组 | 倍数 |
| --- | --- | --- | --- |
| 小对象分配（1e6 次 48B alloc+free） | **71.0 M 次/秒** | malloc 17.8 M | **4.0×** |
| 整数算术（1e7 次，含类型判定） | **37.3 M 次/秒** | 每次装箱到堆 17.5 M | **2.1×** |
| double 算术（1e7 次） | 37.2 M 次/秒 | — | — |
| 短字符串创建（20 万个 1 字节串） | 20.5 M 个/秒 | — | — |
| **GC 停顿：年轻代回收**（4 万老对象堆） | **114.7 µs** | 整堆回收 998 µs | **8.7×** |
| 码位下标（有缓存表） | 53.1 M 次/秒 | 每轮重扫 8.6 M | 6.2× |
| 集合查询（10 万元素） | **15.0 M 次/秒** | 列表线性查找 0.002 M | ~7000× |
| 大整数 1000 位加法 | 3.78 M 次/秒 | — | — |
| 大整数 1000×1000 位乘法 | 3.22 M 次/秒 | — | — |
| 大整数 2000÷1000 位除法 | 12.1 万次/秒 | — | — |
| UTF-8 全码位往返（111 万码位） | 3905.6 万码位/秒 | — | — |

### P2 之后：C 侧解释执行到底有多快

同一份 Impor 脚本（`bench\case_bench.impor`：`fib(25)` + `sumto(1e6)`）：

| 跑法 | 总时长（含启动） | 说明 |
| --- | --- | --- |
| `build\imp.exe bench\case_bench.impor` | **163–191 ms**（4 次取最小 163） | 空脚本基线 54 ms，实际执行约 110 ms |
| `python -m impor bench\case_bench.impor` | 394–1186 ms | 同一台机器，噪声大但最好一次也慢 2.1× |

进程内（不含启动、每组 3 遍取最小）：

| 项目 | 数值 | 备注 |
| --- | --- | --- |
| `fib(25)` | **43.2 ms** | 242,785 次调用，结果 75025 |
| `sumto(1e6)` | **72.9 ms** | 每轮 9 条指令，约 0.073 µs/轮 |
| 拼 2 万个字符 | 325.3 ms | 逐次 `s = s + "x"`，本身是 O(n²) |
| 100 万次函数调用 | 635.7 ms | 含每次 `LOAD_GLOBAL` 取函数 |
| 编译小脚本 | 137,674 次/秒 | 词法+语法+发字节码 |

关键的一步是**整数特化**：`ADD/SUB/MUL` 和四个比较指令先掰位运算判断「两边都是 int32」，
命中就现场算，只有溢出或类型不符才回落到通用函数。`sumto(1e6)` 因此从 151.8 ms 掉到 72.9 ms（2.1×），
`fib(25)` 从 54.9 ms 掉到 43.2 ms。

P2 踩过的三个坑，写在这里省下一次重犯：

1. **`//` 在 Impor 里是注释，不是整除。** `#` 单行、`/* */` 多行，语言里根本没有整除运算符。
2. **`loop` / `func` / `let` 早在 4.0.0 就被删了**，现在只有 `while true`、`def`、`var`。基准脚本里叫 `loop` 的函数会报 E2002。
3. **清扫时不能先释放后读尺寸。** `release_object(o)` 之后那块内存已经还给 CRT，
   再读 `o->size` 就是读已释放内存 —— 大块被反提交时直接 access violation，
   而且只在字符串长到 1000 字节以上（开始走 malloc 兜底）才复现，极难对。改成先存 `uint32_t sz = o->size`。

对照组不是假想敌：`malloc(48)+free` 和「每次运算 malloc 一个 cell」就是最朴素实现的真实做法。
分配器快在「没有锁、没有合并、没有元数据搜索」；NaN-boxing 快在「值根本不上堆」；
分代 GC 快在「只扫刚分配的那一小撮」。

分代这一块的坑值得记下来：最初版本每次晋升都无条件把对象塞进脏集，
结果脏集里躺着整个老年代（4 万个对象），每轮年轻代回收都要把它们全 trace 一遍，
minor 停顿 380 µs，跟整堆差不多 —— 分代白做。改成「晋升时先探测有没有年轻孩子，
真有才进脏集」，加上脏集空时直接跳过哈希表扫描，停顿掉到 114.7 µs。

---

## 怎么用

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\imporc_core"

.\build.ps1            # 编译（默认 64 位）+ 跑 tests\ 下所有测试（核心只编一次，约 20 秒）
.\build.ps1 -Arch 32   # 旧 32 位基线，产物落 build32\（只用来对照 2 GB 天花板）
.\build.ps1 -Compiler zig  # 换 zig cc（clang）：-O1、诊断严格，产物同为 64 位
.\build.ps1 -Lib       # 只出静态库 <out>\impcore.a
.\build.ps1 -Gen       # 重新生成 UCD 表（换 Unicode 版本时）

# 体量审计（换任何目录都能跑）
python -X utf8 tools\loc_audit.py "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
```

编译器默认用 Impor 自带的 `impor\tcc\win32\tcc.exe`，没有就 `-Tcc` 指定。
**必须用 `pwsh`（PowerShell 7）跑**：Windows PowerShell 5.1 会把无 BOM 的 UTF-8 脚本里的中文读成乱码。

### 首次构建：UCD 表不存在是正常的

`src\ucd\ucd_tables.c` 是**生成文件**，16.6 MB，被 `.gitignore` 排除，所以 clone 之后它本来就不在。以前这里只会在构建时报一句「先跑 -Gen」，而 `-Gen` 的说明写着「换 Unicode 版本时」，读起来像可选步骤——照做的人会以为表已经在了。

现在 `build.ps1` 自己处理这件事：

| 情况 | 行为 |
|---|---|
| 表在 | 直接编译 |
| 表不在、有 `python` | 打印为什么、自动跑 `tools\gen_ucd.py`（约 20 秒），再继续编译 |
| 表不在、没有 `python` | 停下来说明两条路：装 Python 后重跑，或在别的机器上生成后拷 `ucd_tables.c` + `ucd_tables.h` 过来 |

实测（移走文件后跑 `.\build.ps1 -Lib`）：自动生成 235,771 行、16,617,126 字节，与生成前**SHA-256 完全一致**——生成器是确定性的，同一份 Unicode 版本跑几次都一样，不会造成"表内容随机漂移"的假 diff。

这是**整个仓库唯一一处构建期需要 Python、运行期完全不需要**的地方。编出来的 `imp.exe` 不链接 Python，也不读任何 Python 文件；Python 只在这里充当"从 CPython 的 `unicodedata` 模块导出 Unicode 15.1.0 数据"的搬运工。后续计划是把这张表也固化成随仓库发布的压缩产物（或改由 C 侧直接解析 UCD 文本文件），届时连这一步都能去掉。

> **生成它的 Python 决定表的内容。** 仓库内这份是 Unicode 15.1.0，来自 Python 3.13 自带的
> `unicodedata`。Python 3.12 及更早自带 14.0.0（或更旧）：实测条数变成 144,762 条、11.3 MB，数据版本更旧；更麻烦的是
> 3.12 及更早的 `east_asian_width()` 对未分配码位返回 `F` 而不是 `N`，旧过滤条件只认 `N`，
> 于是会把 97 万个空码位写进表（71 MB），与仓库里的 16.6 MB 完全对不上。
> 生成器已改为同时接受 `N`/`F`，并在 UCD 版本不是 15.1.0 时打印警告。
> 想字节级复现这份表，用 Python 3.13。

---

## 四条硬规矩

1. **表是生成的，不是手抄的。** `ucd_tables.c` 顶部有 `@generated` 标记，
   `loc_audit.py` 会把它和手写代码分列统计。想改表，改 `gen_ucd.py` 再跑。
2. **不逐码位堆私有区。** 私有区（13.7 万码位）和代理区性质完全一致，
   用区间判断即可，表里一行都不放。
3. **注释和空行不算代码行。** 审计只统计真正的代码行 ——
   把注释写长凑行数，编译器不会因此变快。
4. **往容器里存值必须走 API。** `imp_list_obj_push` / `imp_list_obj_set` /
   `imp_dict_obj_set` / `imp_set_obj_add` 里有写屏障；直接写 `items[]`
   会让「老容器持有新对象」在下一轮年轻代回收里被误清。这是分代 GC 的硬约束。

---

## 和现有代码的关系

- 现有的 `impor/c_runtime.c`（9244 行）继续服务 `impor build`，不动它。
- `imporc_core` 是**下一代核心**，独立编译、独立测试。稳定后按以下顺序接回去：
  1. `c_runtime.c` 的字符串函数改为调用 `imp_unicode`（当前的 `isalpha/toupper` 受 locale 影响，中文环境下行为不一致）；
  2. `dict` 字面量改用 `imp_dict`（现在的实现是 C 侧手写的线性表）；
  3. 两者都稳定后，把 `c_runtime.c` 按模块拆开，`impor build` 改成链接静态库而不是每次都内嵌 9000 行。

详细的分阶段计划见 `ROADMAP-50万行C.md`。

## P4 · 标准库基础设施与 C 层缺陷修复

标准库 `lib/std/` 扩到 **41 个模块 / 8,946 行**，新增十个大模块：

| 模块 | 内容 |
| --- | --- |
| `regex.impor` | 回溯式正则：字符类、量词、选择、分组、锚点，find / find_all / replace / split |
| `search.impor` | naive / KMP / BMH / Rabin-Karp / Z 函数五种串匹配，最长公共前缀与最长重复子串 |
| `lexer.impor` | 通用词法分析器 + Pratt 表达式解析器 + 求值器 |
| `vmsim.impor` | 教学级栈式虚拟机，26 条指令，跑得动 fib / 阶乘 / 数组 |
| `chart.impor` | 终端图表：柱状 / 折线 / 面积 / 散点 / 饼图 / 热力图 / 直方图 / K 线 |
| `game.impor` | 网格、A\*、BFS、碰撞、生命游戏、回合队列、伤害公式、视野 |
| `heapx` / `graph` / `table` / `logfile` 等 | 堆、图、表格、日志等基础设施 |

### 本轮修掉的四个 C 层真 bug

1. **`OP_BUILD_DICT` 不弹键值对**（`imp_vm.c`）：`sp -= 2n` 读完值后又 `sp += 2n` 恢复，
   字典只压了一格却没弹掉 2n 格输入。后果是每次字典字面量当实参传（`f({"a":1})`）
   栈就错位一格，接着就是「对象没有方法 append」这类莫名其妙的报错。
2. **赋值语句的 `pushed` 判定错**（`imp_parse.c`）：`compile_ident_stmt` 里的赋值路径
   已经把值存进全局/局部槽，`compile_stmt` 却一律 `return 1`，顶层于是又发一条
   `STORE_LOCAL 0` 把它再弹一次——**每条赋值语句净少一格栈**。语句一多就下溢，
   表现为「脚本跑到十几行就 0xC0000005」。现在 `compile_ident_stmt` 返回真实的
   「是否留值」，赋值返回 0，表达式语句返回 1。
3. **`class_release` / `inst_release` double free**（`imp_obj.c`）：成员字典是独立 GC 对象，
   自己也会被 `dict_release` 释放，这里再释放一次就把堆踩坏（方法随机"消失"）。
4. **`imp_dict_obj_set` 覆盖 key 时不报 write barrier**：覆盖路径漏记 dirty 集，
   分代回收会把老字典里的年轻值当垃圾。

另外 GC 暂时只走整堆回收（分代路径的脏集维护仍有隐患），确定性优先。

### 现状数字

| 项 | 行数 | 对目标（50 万 C） |
| --- | --- | --- |
| 手写 C | 43,477 | 8.7% |
| 生成 C（UCD 表等） | 235,866 | — |
| C 合计 | 280,712 | 56.1% |
| 标准库 `lib/` | 8,946 | 对百万目标 0.9% |

`conformance` 167/167 全通过，`build.ps1` 全量测试失败 0 项。

## P5.5 · C 层批量对象稳定性攻坚

把 JSON / 正则 / 计时搬进 C 之后，压力测试（20 轮 × 400 元素 JSON、1 MB 正则扫描）随机
`0xC0000005` 崩溃。加一行 `fprintf` 就好、换个编译选项就换个地方崩 —— 这类「布局敏感」的崩溃
最终定位到四个真实缺陷，全部属于「GC 看到的对象和实际活着的对象不是同一批」：

1. **大对象在 GC 视野之外。** 超过 1008 字节的对象原本直接 `malloc`，落在所有 chunk 之外，
   `imp_alloc_owns()` 认不出它们 → 标记阶段当野指针跳过 → 活对象被回收。改为 24 档尺寸池
   （上限 1 MB），大对象也进 chunk；超过 1 MB 才独占 chunk。
2. **内嵌字典被 free 了结构体本身。** `dict_release` 调 `imp_dict_free(&d->d)`，而后者会
   `free(d)` —— 等于把 GC 块内部地址交给 CRT，堆链表当场写坏。新增 `imp_dict_release()`
   只放两张表，不碰结构体。
3. **子指针探测没有归属校验。** `saw_young_probe()` 对容器里未初始化的槽直接解引用，
   晋升阶段必踩。改为和 `mark_value()` 一样先过 `imp_alloc_owns()`。
4. **内置函数批造对象时被自动回收。** `find_all` 一次造几万个对象，这些对象只由 C 局部变量
   持有、不在 VM 值栈上，回收点一跑就全消失（表现为列表长度神奇地少一截：6 万变成 2 千）。
   现在 `call_builtin` 全程 `defer=1`，只在指令边界用新鲜 `sp` 扫根。

另外正则引擎的闭包标记从「每个 STAR 一次 `calloc(全文长度)`」改为共享缓冲 + 栈式撤销：
1 MB 文本上少掉几万次 1 MB 分配，`find_all` 从 451 ms 降到 69 ms，且嵌套闭包不再互相污染。

修完 16 个压力用例全过（含 3 轮重复）、167 个一致性用例 0 失败。实测对比：

| 场景 | C 实现 | 脚本实现 | 倍数 |
|---|---|---|---|
| JSON 解析 20 KB × 20 次 | 33.0 ms | 222.3 ms（2 次折算） | **67×** |
| JSON 序列化 20 KB × 50 次 | 57.6 ms | 178.9 ms（2 次折算） | **78×** |
| 正则 find_all 2 KB | 0.46 ms | 55.1 ms | **120×** |
| 正则 find_all 1 MB / 10 万命中 | 229 ms | —— | —— |
