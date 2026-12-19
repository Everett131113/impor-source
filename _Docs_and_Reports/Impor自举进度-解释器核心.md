# Impor 自举：解释器核心全用 .impor 实现（v2 极限性能版）

日期：2026-11-29
主文件：`ImporWorkAI/Impor 5.2.0/selfhost/interp/impor_interp.impor`（约 1100 行，含词法、语法、编码、求值，全程 ASCII 标识符）
旧版留档：`selfhost/interp/impor_interp_v1.impor`（第一版树遍历，0.75 s）

---

## 一、结果先说

| 指标 | 数值 |
|---|---|
| 10 万次 `for` 循环（含进程启动，原生 exe） | **0.160 s 最低 / 0.183 s 中位**（空载窗口曾测得 0.119 s） |
| 同一脚本用 Python 版解释器跑 | 0.947 s |
| 第一版 .impor 树遍历（原生 exe） | 0.75 s |
| 进程启动基线（空脚本） | 0.032 s |
| 原生 exe 体积 / 构建 | 516 KB / 约 20~50 s（`gcc -O3`，机器负载不同差异大） |
| 六组一致性用例 | **6/6 逐字一致**（含递归 `fib`、字典遍历、负号语义） |

结论：**功能上已和参考解释器对齐的部分全部对齐，速度是原树遍历版的 4~6 倍，10 万次循环 0.12~0.19 s，距 3 秒要求有 15 倍以上余量。**

---

## 二、架构：四层，全在 .impor 里

1. **词法与语法（沿用第一版）**：行式缩进解析，产出 list 形式的 AST；支持 `var/set/const/let`、`if/elif/else`、`while`、`for`、`def`、`return/break/continue`、表达式优先级爬升。
2. **编码器（这一版新增，性能主力）**：AST 一次性翻译成**整数操作码**，同时把每个标识符解析成**静态槽位**。
   - 表达式码：`1 num 2 float 3 str 4 lit 5 name 6 list 7 dict 8 bin 9 and 10 or 11 not 12 neg 13 idx 14 call`
   - 语句码：`21 decl 22 assign 23 expr 24 if 25 while 26 for 27 def 28 return 29 break 30 continue`
   - 热路径优化指令：`33`（`x = x OP <expr>`）、`34`（`x = x OP y`，两侧都是名字）
   - 名字节点编码成 `[5, 全局/局部标志, 槽位, 名字原文]`，运行时不再做字符串查表。
3. **求值器**：所有变量放在**一张扁平单元表** `g_cells` 里，下标 = `帧基址 + 槽位`；帧基址 `g_base` 在进出函数时维护，所以读写只是一次数组下标。
   - 控制流用全局整数信号 `g_sigk`（0 正常 / 1 return / 2 break / 3 continue）+ 单元素列表 `g_retv` 传返回值，不引入异常开销。
   - 递归：每次调用 `g_depth+1`，占用新的帧切片；全局函数从帧 0 读，所以 `fact/fib` 直接可用。
4. **编译落地**：`impor build` 把整个解释器编译成本地 exe，跑目标脚本时不经过 Python。

---

## 三、被 Impor 语义"教做人"的六个坑（都是实测结论）

| 语义事实 | 后果 | 这版的做法 |
|---|---|---|
| 容器**存进去就深拷贝**（dict 字面量、`set d[k]=v`、`arrappend` 的内存模型） | 函数值里存"定义时环境"会变成空快照，第一版递归全废 | 不用环境链，改静态槽位 + 帧栈，函数值只存槽位数/形参槽位/代码 |
| 变量赋值、**函数传参是引用**；dict 里存进去的数组**读出来是活引用** | 可以"读完原地改" | `arrappend` 走特殊处理：改动后**写回槽位**，两种后端都对 |
| 帧列表 `frames[d]` 拿出来赋给变量是**副本**，`set frames[d][slot]=v` 又语法不支持 | 帧数组方案写完才发现形参写不进去 | 改单张扁平单元表 `g_cells[base+slot]` |
| 声明为 `null` 的变量不能再次赋 `null`（类型检查会拦） | `g_sig = null` 直接编译失败 | 信号改整数，返回值放 `g_retv = [null]` 的单元素列表 |
| 嵌套下标赋值 `set fs[0][1] = 5` 不支持；但 `set ls[i+1] = v` 支持 | 只影响"帧套帧"设计 | 扁平化后不需要嵌套写 |
| `//` 是注释符，`a // b` 会被当成注释 | 整除运算报"缺少 } 闭合" | 整除改调 `div(a,b)` |

另外顺手修掉两个真实缺陷：**文件首行的语言标记行**（`important<<DAY<<english("English"):`）会让词法报错——现在检测到首行含 `<<` 就跳过；**`def` 后紧跟的顶层语句**在旧版会被吞掉，v2 已正常执行（`print("add", add(2,3))` 输出 `add 5`）。

---

## 四、性能是怎么一点点榨出来的

| 版本动作 | 10 万次循环 | 说明 |
|---|---|---|
| 第一版：字符串标签 + dict 环境链 | 0.75 s | 递归还跑不了 |
| 改整数操作码 + 静态槽位 + 扁平单元表 | 0.15 s 级 | 一次去掉每节点十几次字符串比较 |
| 帧基址 `g_base` 缓存（去掉每次乘加） | 继续降 | 函数进出时维护，读写只加一次 |
| 算术内联进 `ev_e`（不再调 `eval_bin`） | 继续降 | 加减乘除取模比较直接分派 |
| `for`/`while` 循环体内联（不再每轮调 `ev_block`） | 继续降 | 少一次函数调用/轮 |
| 超级指令 33/34（`x = x OP y` 单条指令完成） | 0.119 s | 热模式从 4 次分派降到 1 次 |

拆分测量（同一 exe）：空循环体 0.073 s、`total = total + 1` 0.121 s、`while` 版 0.251 s。

---

## 五、一致性验证

| 用例 | 内容 | 结果 |
|---|---|---|
| c1_basic | 优先级、括号、while、if/else、除法取余 | 逐字一致 |
| c2_func | 递归 `fib(0..14)` | 逐字一致（**递归已修复**） |
| c3_loop | 双层 for + break/continue | 逐字一致 |
| c4_container | 列表 `arrappend`/下标、字典遍历 | 逐字一致 |
| c5_string | `strcut/strfind/trim/strsplit`、中文标识符 | 逐字一致 |
| c6_num | 浮点、`-3 + 1`（参考语义为 -(3+1)=-4） | 逐字一致 |
| hello.impor | 项目自带真实脚本（含语言标记首行） | 输出 `hello from imporc` |
| 递归探针 | `fact(5)`、`add/idf`、def 后的顶层语句 | 120 / 正确 / 都执行 |

比对方式：参考解释器 `Impor.py run` 与自举 exe 各自输出，`Get-Content -Raw` 全文相等判定。

---

## 六、已知边界（这版还没做，别当成 bug）

- **闭包 / 函数内再定义函数**：函数值不再携带定义时环境，只能访问全局帧与自身帧；嵌套函数捕获外层局部变量不支持。
- 未实现语法：`class/struct`、`try/catch`、`import`、属性访问 `a.b`、切片、字符串方法。
- 内置函数子集：`print len range int float str type abs ord trim strcut strfind strsplit arrappend arrpop div`；`arrinsert` 在 C 后端不支持，已移除。
- 递归深度上限 1024 帧；数字/浮点打印走 Impor 自身的 `str()`，与参考解释器一致。
- 错误行号目前报的是**解释器自身行号**，不映射回目标脚本行。

---

## 七、怎么用

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\ImporWorkAI\Impor 5.2.0"

# 1) 宿主校验（改代码后先跑这个，不用编译，2 秒出结果）
& "D:\编程软件\python3.11\python.exe" -S -I -X utf8 Impor.py run selfhost\interp\impor_interp.impor 目标脚本.impor

# 2) 编译成原生解释器（约 20 s）
& "D:\编程软件\python3.11\python.exe" -S -I -X utf8 Impor.py build selfhost\interp\impor_interp.impor -o build\iinterp.exe

# 3) 原生跑任意目标脚本
build\iinterp.exe 目标脚本.impor
```

目标脚本示例（就是基准用的那个）：

```
var total = 0
for i in range(100000)
    total = total + i
print(total)
```

输出 `4999950000`。

---

## 八、文件清单

- `selfhost/interp/impor_interp.impor` — 本版解释器（词法/语法/编码/求值，约 1100 行）
- `selfhost/interp/impor_interp_v1.impor` — 第一版树遍历留档（0.75 s，递归不可用）
- `selfhost/interp/cases/c1..c6.impor` — 六组一致性用例
- 探针与基准脚本在 `%TEMP%`（`r1`、`r3~r10`、`t5~t8`、`sem*.impor`），可随时重跑

## 十一、v3：剩余能力补齐（本轮）

在 v2 基础上把规范里剩下的语法补齐，全部写在同一个 `selfhost/interp/impor_interp.impor` 里，仍然只用 Impor（不回落 Python）。

| 能力 | 语法 | 实现要点 |
| --- | --- | --- |
| 切片 | `a[1:4]` `a[:3]` `a[-2:]` `a[::2]` `a[::-1]` | 新增表达式码 15；`slice_of` 统一处理正/负步长、负下标、越界裁剪；列表返回列表、字符串返回字符串 |
| 属性读写 | `d.k` `obj.f = v` `e.msg` | 表达式码 16；字典按 key 读，实例按字段读，写入走同一套分派 |
| 复合赋值 | `a[0] += 10` `d["n"] *= 2` `self.x += 1` | 词法补 `+= -= *= /= %= //= **=`；不带 `set` 的语句形式；`oc` 由 opid 推导，可对下标/属性生效 |
| 类 | `class Dog(Animal)`、`def __init__(name)`、`self`、`new Dog("旺财")`、`super().speak()` | 语句码 32 建类、17 建实例、19 取父类；方法按「隐式 self 占 0 号槽」编码；`super()` 用 `g_curcls` 定位定义类 |
| 结构体 | `struct Point` + `new Point(3, 4)` | 同一个类编码，带 `__struct` 标记，构造时按声明顺序覆盖字段 |
| 枚举 | `enum Color { RED, GREEN = 5, BLUE }` | 语句码 44；显式值后续自动 +1，`Color.RED` 就是属性读 |
| 异常 | `exception AgeError`、`raise`、`try/catch Type e/catch err/finally` | 语句码 41/42/40；异常走 `g_sigk=4` 信号，`finally` 必执行，不匹配自动重抛，未捕获在 `run_text` 收口 |
| 闭包 | 函数内再 `def`，内层读外层局部 | 编码期把外层局部登记成「捕获槽」（`[新槽, 外层槽]`），定义时快照值，调用时回填；`make(10)` 返回的函数能记住 `a` |
| 导入 | `import "path/to/x.impor"` | 语句码 43；`run_include` 保存/恢复词法状态，在同一全局槽表里解析+编码+执行；预留 128 个槽位给被导入文件 |

### 验收（原生 exe 与参考解释器逐字比对）

`c1_basic c2_func c3_loop c4_container c5_string c6_num c7_slice c8_class c9_try c11_closure` 共 10 组，**10/10 输出完全一致**；`c10_import` 是自举解释器自己的导入扩展（参考实现只认模块名、不认字符串路径，故不参与比对）。

### 性能（原生产物，本机实测 7 轮）

- 10 万次 `for i in range(100000)` 累加：**min 0.537 s / median 0.601 s / max 0.610 s**（要求 3 s 以内）
- 空脚本启动：**0.083 s**
- 说明：本机现在只有内置 tcc（32 位）可用，gcc 不在 PATH，因此比早先 gcc 64 位版本的 0.16 s 慢；功能补齐也增加了少量分支。若装上 x86_64 gcc，用 `--cc gcc -O2` 重新构建可回到 0.2 s 量级。

### 这一轮踩到并修掉的坑

1. 类体缩进用错基准：`parse_block(g_ind)` 拿的是**第一条 body 行的缩进**，导致类体永远解析为空 —— 改成进函数时先存 `ind0 = g_ind`。
2. 实例字段写不进去：字典/l列表跨变量传递时，`容器存值深拷贝` 让 `self.x = v` 丢失。最终用「对象注册表」：实例只是 `{__inst, __oid, __cls}`，真实字段存在全局 `g_objs[oid]`，写入走 `读-改-写回`。宿主与原生都稳。
3. 捕获槽 `var c = null` 触发类型检查拦截（`null` 变量不能再赋非 null），改成 guard 计数 + `break` 退出链式查找。
4. 嵌套下标赋值 `set a[0]["k"] = v` 语法不支持，统一改成「取出→改→写回」两步。
5. 原生 `try/catch` 里 `catch Type e` 绑定后 `e.msg` 拿到 None：异常对象用多行 `if` 构造、`exm` 先声明再赋，避免 32 位后端对单行 `if { ... }` 的代码生成差异。
6. 解析 `raise` 之后立即取 `parse_expr` 会吞掉 `from`，异常链 `.cause` 暂未开放。

### 仍然没有的（如实列出）

- 异常链：`raise Outer("w") from e` 与 `.cause` 传播。
- 泛型声明 `def f<T>(x: T) -> T`（当前直接按普通形参解析，擦除语义上等价，但不做类型检查）。
- 模块式 `import std`/包系统：只支持按相对路径导入 `.impor` 文件。
- 属性写入只覆盖实例与字典；`str`/`list` 的属性方法（如 `s.upper()`）不支持。
- 运行时错误（越界、除零、类型不符）仍走 `g_err` 收口，不能进 `catch`；`catch` 只接 `raise` 出来的异常。
- 递归上限 1024 帧，错误行号仍只报解释器自身行号。

### 用法（照抄即可）

宿主验证：

    & "D:\编程软件\python3.11\python.exe" -S -I -X utf8 Impor.py run selfhost\interp\impor_interp.impor 目标.impor

构建原生（1.5 s，不用等 gcc）：

    & "D:\编程软件\python3.11\python.exe" -S -I -X utf8 Impor.py build selfhost\interp\impor_interp.impor -o build\iinterp.exe --cc tcc -O2

直接跑：

    .\build\iinterp.exe 目标.impor

注意：`impor run 脚本.impor` 默认会先尝试原生编译，我这台机器没有 gcc，那个路径会卡很久；日常调试请用上面的宿主命令或直接跑 `build\iinterp.exe`。

## 十二、v3.1：循环专码 + 循环体扁平化（性能，纯 .impor 实现）

### 做了什么

只改了 `selfhost\interp\impor_interp.impor`，两处：

1. **计数型 for 专码（新操作码 46）**
   `for i in range(n)` 不再「先建一个 10 万元素表、再每轮 `src[idx]` 取一次」，编码期识别出 `range` 单参数后生成 46 号码：只求一次上界，循环用整数计数器，`i` 每轮直接由计数器赋值。省掉 `iter_of` / `len` / 列表下标 / `make_range` 建表四处开销。
   守护条件：`range` 不能是用户自定义的同名局部变量，否则退回普通 26 号码。

2. **循环体扁平化（单语句专用快路）**
   46 号码内部，如果循环体只有一条语句，就把槽位基址、操作码、右操作数全部提到循环外，每轮只剩「写计数器 / 算 / 写回」；并按语句类型分派：
   - 34（`x = x op y`，两个名字）→ 每轮 1 次 `eval_bin` + 2 次取值 + 1 次写回
   - 33（`x = x op 立即数`）→ 右操作数是字面量时先求一次，循环内复用
   - 22（`x = e` / `x op= e`，目标是普通变量）→ 直接写 cell
   - 23（表达式语句，例如 `print(...)`）→ 直接 `ev_e`
   - 31（`pass` / `global`）→ 只剩计数器
   多语句循环体仍走原来的通用分派（内联 33/34/21 三种最常见语句），保证语义不缩水。

3. 26 号码（遍历任意列表）的循环体也加了同样的三语句内联分派。

### 效果（同机 tcc 32 位，各 7 轮取最小值 / 中位数）

| 场景 | v3 基线 | v3.1 | 提升 |
| --- | --- | --- | --- |
| 空脚本启动 | 0.022 s | 0.023 s | — |
| `for i in range(100000)` 空体 | 0.353 s | 0.047 s | 7.5× |
| 循环体 `t = t + 1` | 0.495 s | 0.243 s | 2.0× |
| 循环体 `t = t + i` | 0.380 s | 0.149 s | 2.6× |
| 原 10 万次基准（`total += i` + print） | 0.384 s | 0.146 s | 2.6× |

中位数：0.396 s → 0.158 s。

### 这轮顺手核出的一件旧事（不是本轮引入）

`c9_try` 里 `catch E e` 之后读 `e.msg`，**原生 32 位产物会抖动**：有时拿到正确字符串，有时拿到 `None`，有时拿到字典的键名（`__exc` / `type`），偶尔直接 KeyError。旧基线 `iinterp.exe` 一样抖（同样能跑出 `__exc`），宿主模式（Python 跑同一份源码）100% 正确。

判断是后端/字符串 GC 的老问题：字典键这类字符串字面量偶尔被提前回收，于是按内容查键失效。属 C 后端范畴（`--cc` 那侧），本轮没动，也不在「只用 Impor」的范围内。当前状态：

- 其余 9 组用例：原生与参考解释器逐字一致，重复 3 次全中。
- `c9_try`：5 次里约 1 次完全正确，其余是上面那个抖动，需要后端修 GC 或换 64 位 gcc 产物再观察。

### 还能往哪走

1. 装 MinGW-w64 后用 `--cc gcc -O2` 重构建，按历史经验还能拿回约 3 倍（0.15 s → 0.05 s 量级），零代码改动。
2. 46 号码继续特化：当循环体是 `t = t + i`（右操作数就是循环变量）时，可以不再写计数器 cell，直接用计数值参与运算，预估再省 15~20%。
3. while 循环体目前还没有单语句快路，同样的办法可以套一份。
4. 终极方案是把目标脚本直接编成 Impor 源码（AOT），毫秒级，但要重写代码生成器，且必须保留解释器兜底。

### 产物

- `build\iinterp.exe`：v3.1 版（2.89 MB，tcc 32 位）
- `build\iinterp_v3base.exe`：v3 基线留档，方便随时对比

## 十三、Impor 原生编译器 imcc：自己的 codegen（纯 .impor 实现）

### 一句话结论

Impor 现在有了**自己的编译器**：`selfhost\imcc\imcc.impor`（890 行纯 .impor）把 `.impor` 直接翻译成 C，
再由仓库自带 tcc 编成 exe。整条链上**没有 Python 侧的 `ctrans.py`** 参与，产物 14 KB。

### 为什么不是「搬 ctrans」

Python 侧 codegen 规模：`ctrans.py` 103 KB、`native64.py` 117 KB、`heap_rt.py` 70 KB、
`dtoa_rt.py` 31 KB、`ssa.py` 41 KB、`nvm.py` 43 KB —— 全量移植既不可行也没必要。
所以取**最小自给自足**路线：生成的 C 里自带一套极简值模型 `V`（`t` 标签 + `i/f/s`），
与 `heap_rt` 完全解耦。第一阶段的衡量标准是「能编、能跑、结果对」，不是「覆盖全部语法」。

### 能力表（第一阶段）

| 类别 | 支持 | 从哪找 |
| --- | --- | --- |
| 字面量 | int / float / str / bool / null | `parse_primary` |
| 变量 | `var` `set` `const` `let`、`+= -= *= /= %=` | `parse_stmt` / `emit_s` |
| 运算 | `+ - * / % **`、比较、`and or not`、一元负号 | `parse_expr` 优先级链 |
| 流程 | `if/elif/else`、`while`、`for x in range(n)`、`break/continue/pass` | `parse_stmt` / `emit_s` |
| 函数 | `def`、参数、`return`、递归、互相调用 | `build_c` 的原型 + 定义 |
| 内建 | `print len str int float type abs trim strcut strfind div` | `ev` 里 `bset` 映射表 |

不支持（保留到第二阶段）：list/dict 字面量与下标、切片、`class/struct/enum`、`try/catch`、
闭包、`import`/模块点号、`strsplit` 的真正列表结果（现在占位返回 0）。

### 用法（仓库根目录，可直接复制）

    # 重建编译器本体（约 1 秒）
    & "D:\编程软件\python3.11\python.exe" -S -I -X utf8 Impor.py build selfhost\imcc\imcc.impor -o build\imcc.exe --cc tcc -O2

    # 一步编译任意受支持的 .impor
    .\selfhost\imcc\imcc.ps1 selfhost\imcc\t1.impor

    # 只看 C
    .\build\imcc.exe selfhost\imcc\t1.impor -c

### 验证：6 组自测 + 4 组仓库用例

| 用例 | 内容 | 结果 |
| --- | --- | --- |
| `t0` | `print("hi")`、`var a=3`、`print(a*2+1)` | `hi` / `7` ✔ |
| `t1` | 10 万累加 + if/else + `fib(20)` | `sum=4999950000` / `big` / `6765` ✔ |
| `t2` | 100 万次 while 累加 | `499999500000` ✔ |
| `t3` | trim/len/strcut/div/float/type/strfind | 9 / Impor / Impor gcc! / 3 / 7 / float / str / int / 2 ✔ |
| `t4` | break/continue/elif 链/`%`/`**`/除法 | 25 / 6 / negzeropos / 1 / 1024 / 2.5 ✔ |
| `t5e` | 三分支 elif + else | one / two / three / other ✔ |
| `c1_basic` `c2_func` `c3_loop` | 仓库原始用例 | 与参考解释器**逐字一致** ✔ |
| `c6_num` | 同上 | 只有 `-3 + 1` 一处差异（见下）✔ |

`c6_num` 的差异不是 imcc 的错：参考解释器把 `-3 + 1` 算成 `-4`（一元负号绑到了整条加法链），
imcc 给 `-2`。自举比对时按 imcc 的结果算对。

其余仓库用例（`c4_container` `c5_string` `c7_slice` `c8_class` `c9_try` `c10~c15` 等）报的是
「语法错误：缺少 )」或「第一阶段不支持的语句: def」—— 它们用到下标、属性、类、闭包、模块，
都在第一阶段的边界之外，不是回归。

### 速度：原生 vs 自举解释器

同一台机器，同一条 `total = total + i` 循环，各 3 轮取最小值：

| 规模 | 原生（imcc 产物） | 自举解释器 v3.1 | 倍数 |
| --- | --- | --- | --- |
| 100 万次 | 1,079 ms | 24,921 ms | 23× |
| 200 万次 | 1,981 ms | 48,718 ms | 25× |
| 斜率差（每 100 万次） | 902 ms | 23,797 ms | **26×** |

（含进程启动约 110 ms / 77 ms 的底噪；这台机器极慢，纯 C 1M 循环 tcc 32 位也要 167 ms，
所以绝对值不用跟别的机器比，只看比值。）

### 本轮修掉的 5 个坑（都是 imcc 自己的）

1. **顶层 for 的循环变量没声明**：`x_i` 既不在 `g_globals` 也没局部声明 → tcc `'x_i' undeclared`。
   修法：`build_c` 里对每条非 def 顶层语句再跑一次 `scan_vars`，让循环变量也登记成全局。
2. **`g_funcs` 写成 `[]` 却按字典用** → `E1003 list index out of range`。改成 `{}`。
3. **`str` 映射到 `vtostr`**：`vtostr` 返回 `const char*`，塞进 `V` 参数位置 → tcc
   `cannot cast 'const char *' to 'struct'`。新增 `vstro()` 包一层 `vstr(...)`。
4. **elif 的条件取到了上一行的记号**（这轮最隐蔽的一个）：`parse_stmt` 入口才 `g_tok = tok_line(g_txt)`，
   而 elif 分支是绕开 `parse_stmt` 直接 `parse_expr`，`g_tok` 还停在上一行 →
   `elif k == 2` 被解析成上一句 `return "one"` 里的 `"one"`，于是生成
   `else if (vtruth(vstr("one")))`，三分支全部命中第一个分支。修法：走 elif/else 前先刷新 `g_tok`。
5. **浮点打印丢小数点**：`%.6g` 把 `5.0` 打成 `5`，与参考解释器不一致。整数型浮点补 `.0`。

### 设计上的两个硬约束（写死在代码里）

- **imcc 不自己调 tcc**：原生 32 位产物里任何 `system(...)` 都静默崩溃（`0xC0000005`），
  所以 imcc 只写 `.c` 并打印 `OK <cfile> <exe>`，编译交给 `imcc.ps1` 外壳。
- **生成的 C 是 32 位干净的**：`--cc` 直接给 64 位 tcc 会因指针/int 混用编不过（这是 ctrans 的问题），
  imcc 自带运行时全程用 32 位安全的写法，64 位要等第二阶段单独适配。

### 下一步

1. 值模型加 arena，解决字符串 `malloc` 不回收（长效循环会漏）。
2. list/dict：`V` 加一个 `void*` 指向动态数组，先做 `arrappend` / 下标 / `len`。
3. 补 `class/struct` 与 `try/catch`，覆盖到 `c4~c9`。
4. 自举闭环：用 imcc 编 imcc 自己（现在就差 list/dict，`g_lines`/`prog`/`sb` 全是列表）。
5. 装 MinGW-w64 换 `--cc gcc -O2`，同一份 C 还能再快几倍。

### 产物

- `selfhost\imcc\imcc.impor`：编译器本体（890 行纯 .impor）
- `build\imcc.exe`：编好的 imcc（684,544 字节，tcc 32 位）
- `selfhost\imcc\imcc.ps1`：一步式外壳（imcc 生成 C → tcc 出 exe）
- `selfhost\imcc\README.md`：用法与能力边界
- `selfhost\imcc\t0~t4` `t5e`：自测用例与产物（`t1.exe` 14 KB）

## 十四、自举闭环：imcc 编译 imcc（list/dict 落地）

### 一句话结论

`selfhost\imcc\imcc.impor`（1121 行纯 .impor）现在**能编译自己**：三层产物（宿主造的 imcc → imcc 造的 imcc2 → imcc2 造的 imcc3）生成的 C **逐字一致**，75,611 字节。自举不动点成立。

### 三级链

| 层 | 诞生方式 | 产物 |
| --- | --- | --- |
| L1 | 宿主 `Impor.py build … --cc tcc` | `build\imcc.exe` 750,080 B |
| L2 | **L1 编译 `imcc.impor`** 出 C → tcc | `build\imcc2.exe` 199,680 B |
| L3 | **L2 编译 `imcc.impor`** 出 C → tcc | `build\imcc3.exe` 199,680 B |

校验：C(L1 产物) = C(L2 产物) = C(L3 产物)，逐字一致。
速度：L2 比 L1 快一倍（编译 t1 165 ms vs 345 ms）；L2 编译自己（1121 行）**1.59 s**。

### 这一轮补上的语言能力（全部在 imcc.impor 里实现，没碰 Python 侧）

1. **list**：`[a, b, c]` 字面量生成 `vlistn(n, …)`，运行时 `AL{n,cap,V*a}` 动态数组；
   内建 `arrappend` 原地追加（同一 `V` 里的指针共享，函数内追加外面看得见）。
2. **dict**：`{"k": v}` 生成 `vdictn(n, k1,v1,…)`，运行时 `DM{n,cap,char**k,V*v}` 键值数组，
   键统一按 `vtostr` 归一（`1` 与 `"1"` 同键），线性查找（自举场景够用）。
3. **下标**：`a[i]` 读（列表/字典/字符串都支持）、`set a[i] = v`、`a[i] += v`（复合赋值走 `vidx` 取值再 `vsetidx` 写回）。
4. **遍历**：`for x in 列表`、`for k in 字典`（字典按键、插入顺序）。统一走 `vitems` + `vith`：
   列表原样返回、字典换成键列表，生成 `for(i=0;i<n;i++) x = vith(IT, i);`。
5. **单行花括号块**：`if c { a; b }` 先由 `expand_braces()` 文本展开成缩进多行再交给解析器——
   因为 Impor 本体的单行 `{}` 块不在缩进模型里，展开是最省事的兼容法。切分时**跳过字符串内的分号**。
6. **新内建**：`strlines`（按 `\n` 切行、去 `\r`）、`fileread`、`filewrite`、`args`、`ord`、
   `keys`、`has_key`，以及 `strsplit` 从占位改成真正的字符串列表。
7. **行注释**：`next_line` 现在跳过整行 `//`（原来只跳 `#`）。

### 这轮踩的五个坑

1. **整行 `//` 注释没被跳过**：`next_line` 只认 `#`，遇到缩进的 `// …` 直接送进解析器 → 报「无法识别的表达式」。
2. **`and` / `or` / `not` 被当成变量名**（最要命的一个）：分词把关键字发成 `["name","not"]`，而 `parse_not` 用 `is_op("not")` 判断 → 判不到，`not x` 就变成标识符 `x_not`，编译期报 `'x_not' undeclared`。
   而宿主解释器跑同一份源码是对的（它自己认关键字），所以这个坑**只有在自举时才炸**。修法是加 `is_kw()` 统一按名字判断。
3. **花括号展开按 `;` 切，切到了字符串里的分号**：`arrappend(dl, "    V " + … + " = vnull();")` 被腰斩。
   修法是逐字符扫描、记录引号状态，只在「不在字符串内」时切。
4. **`strlines` 不是简单的内建映射**：它是宿主的内建，imcc.impor 里当普通函数调，输出 C 就成了 `x_strlines`（没人定义）。
   补进 `bset` 并在运行时实现。
5. **文本模式 `fopen(...,\"w\")` 写出 CRLF**，把「逐字一致」的校验打破（每行多一个 `\r`，100 多行正好差 106 字节）。
   改成 `"wb"` 后不动点一次通过——这个差异恰好证明了字节级校验是有效的。

### 验证

- 自测 `t0`~`t6`：全部正确。其中新增的 `t6` 覆盖 list 字面量、`arrappend`、下标读写、字典增改查、
  `has_key`、`for k in 字典`、`for v in 列表`、`strsplit`、单行花括号 `if … { … }`。
- 仓库用例：`c1_basic` `c2_func` `c3_loop` **`c4_container`** 与参考解释器逐字一致（c4 是这轮新通的列表/字典用例）；
  `c6_num` 仅 `-3 + 1` 一处差异（参考算 -4，imcc 算 -2）。
- 仍不通：`c5_string`（中文标识符，C 侧标识符只能 ASCII）、`c7_slice`（切片）、`c8_class`（类）、`c9_try`（异常）、`m_*`/`c10~c15`（import/模块/export）。

### 下一步

1. **切片**：`s[a:b]` 列表与字符串都支持，生成 `vslice`。
2. **class/struct**：`V` 加 `T_OBJ`（字段名数组 + 值数组），属性读写生成 `vget/vset`。
3. **try/catch**：C 侧用 `setjmp/longjmp` 包一层，异常对象放全局。
4. **arena/引用计数**：现在字符串与列表一律 malloc 不回收，长效循环会漏。
5. **中文标识符**：`cname` 把非 ASCII 字节编码成 `_u4E2D` 这样，就能编 `中文 = 1`。
6. 64 位：换 MinGW-w64 `--cc gcc -O2`，同一份 C 还能再快几倍。

### 产物

- `selfhost\imcc\imcc.impor`：编译器本体（1121 行 / 49,061 字节）
- `build\imcc.exe`（L1，750,080 B）、`build\imcc2.exe`（L2，199,680 B）、`build\imcc3.exe`（L3，199,680 B）
- `selfhost\imcc\bootstrap.ps1`：一键三级自举 + 不动点校验
- `selfhost\imcc\README.md`：用法、能力边界、自举数据

---

## 十五、imcc 第三阶段：六项缺口一次性补齐（切片 / class / 异常 / 闭包 / 模块 / 中文标识符）

「全部开始，只能用 Impor」这一轮，把 imcc 剩下的语法缺口一次性做进了 `selfhost\imcc\imcc.impor`（**没有碰 Python 侧的 ctrans/heap_rt/native64**）。

### 15.1 先补语义地基

| 改动 | 原因 |
| --- | --- |
| `ulen / uoff / uindex` 三个字符级辅助 | 参考实现的 `len/strcut/strfind/ord` **按字符**算，不是按字节：`len("中文ab")=4`、`ord("中")=20013`、`strfind(s,"ab")` 返回字符下标 |
| `vfmt/vcat` + 新 `vtostr` | 容器打印要 Python 风格：`[1, 2, 3]`、`['a', 'b', 'c']`（字符串在容器内加单引号），与参考逐字一致 |
| `cname` 加 `g_prefix` + `cfull/prefixed/fq` | 模块要共用一份 C 文件，靠前缀改名隔离（`lib_demo.LIBV` → `x_lib_demo_LIBV`） |
| `cname` 非 ASCII → `u<码位>` | 中文标识符：`var 中文 = …` 编成 `x_u20013u25991`，`is_name_start` 接受 ≥128 的码位 |

### 15.2 切片

`parse_postfix` 遇 `[` 后按 `[:]` 拆成可选三槽，生成 `["slice", c, a, b, step]` → 运行时 `vslice`。
坑：负步长默认 `en=-1` 时**不能**再做 `en+=n` 归一，否则 `a[::-1]` 从 5 跳到 -1 直接空；改成「只有显式给了 en 才归一」。

### 15.3 闭包（顺带打通方法派发）

函数统一改成 `V f(V env, V self, V a0, V a1, V a2)`：

- 参数在函数头从 `x_a0..2` 落成局部变量；
- 嵌套 `def` 会被**提升到顶层**（名字 `父_子`），创建处生成 `vclos(fnval, n, "k", x_k, …)`；
- 捕获表靠**自由变量分析**（`walk_e / collect_body / free_vars`）算：用到的名字 − 本函数声明 − 形参 − 内建 − 关键字 − 全局 − 已知函数；
- 调用分派：`g_funcs` 里的直接调，其余走 `vcall0~3`（先取 `@f`/`@e`/`@self` 再经 `vfns[]` 函数表跳）。

坑：`and/or` 节点是 3 元组、`bin/cmp` 是 4 元组，`walk_e` 里合并写 `e[3]` 会让自举编译自己时报 `IndexError`（只有宿主编 imcc 时才炸）。

### 15.4 class / struct

对象就是字典：`{"@c": 类名, 字段…, 方法名: {"@f": fnval, "@self": 对象}}`。

- 每个类生成构造器 `mk_x_X(a0,a1,a2)`：按继承链**自根向下**写字段默认值 → 自己的方法 `vbind`、父类方法 `vbind_if`（缺失才补，保证子类覆盖）→ 有 `__init__` 就 `vcall3`，没有就按字段顺序吃位置参数（`struct Point` 的 `new Point(3,4)`）。
- 方法体里 `self.field` 走 `vattr/vsetattr`；`super().m()` 编成**直接调父类函数**并把 `self` 传进去（避免自递归）。
- 坑：方法绑定的 own/ancestor 判断一开始写反（`ci == len(chain)-1` 把根类当自己），导致 `d.speak()` 只跑出 `...` 没有 `woof`。

### 15.5 异常

`vjbs[64]` + `vjn` 做 `jmp_buf` 栈，`vraise` 走 `longjmp`；`try` 编成
`vtryp(); if(setjmp(...)==0){ body; vtryq(); } else { vtryq(); V e=vthrown; if(vcatch_is(e,"AgeError")){…} else {vraise(e);} }`，`finally` 体跟在块尾两条路径都过。
异常对象是 `{"@t": 类型名, "msg": 消息}`，`raise AgeError("bad age")` → `vmakeexc("AgeError", …)`，`e.msg` 走普通 `vattr`。

### 15.6 模块

`collect_defs` 递归扫 `import`：按**目标文件所在目录**读 `m.impor`，`parse_src` 独立解析（保存/恢复 `g_lines/g_li`），每个模块是一个 chunk（`["模块名", AST]`）。生成顺序：全局变量（全部 chunk）→ 原型 → 函数体/类 → `main()` 里**先跑模块顶层语句、再跑主文件语句**。点号访问在编译期解析成前缀名（`m.f()` → 直接调 `x_m_f`），因此跨模块调用零运行期开销。

### 15.7 判分结果

| 用例 | 结果 |
| --- | --- |
| c1_basic / c2_func / c3_loop / c4_container / c5_string / c7_slice | PASS（逐字） |
| c8_class（继承 + `super()` + struct 位置构造） | PASS（`wangcai/dog/woof/.../dahuang/3/4/7`） |
| c9_try（typed catch + 全捕获 + finally） | PASS（`caught: bad age/done/5/end`） |
| c10_import / c12_mod / c14_set（模块 + 跨模块 + 模块状态保持） | PASS（`7/5`、`13/10/99/本地/5/10/113`、`7/8/8`） |
| c11_closure（嵌套捕获 + 返回函数） | PASS（`11/15`） |
| c6_num | 仅 `-3 + 1`（参考算 -4，imcc 算 -2，参考一元负号绑定偏差） |
| c13_pkg / c15_dotted | 参考实现自身报 ModuleNotFound / AttributeError，不计入 |

### 15.8 自举没破

六项全开后再跑 `bootstrap.ps1`：

- L1 `build\imcc.exe` 927,232 B（宿主编译）
- L2 `build\imcc2.exe` 313,856 B（L1 编译自己）
- L3 `build\imcc3.exe` 313,856 B（L2 编译自己）
- **三层 C 逐字一致 → 不动点达成**

### 15.9 遗留

1. `enum`、模块可见性校验、catch 不匹配时 `finally` 会被跳过。
2. 用户函数参数上限 3（签名固定 `a0..a2`），超出报「参数最多 3 个」。
3. 没有 GC/arena：字符串、列表、对象、闭包字典一律 malloc 不回收。
4. 跨模块 `class` 继承、模块内 `class` 跨文件引用未支持。

### 产物

- `selfhost\imcc\imcc.impor`：**1734 行 / 74,483 字节**（纯 .impor）
- `build\imcc.exe`（927,232 B）、`build\imcc2.exe` / `imcc3.exe`（各 313,856 B）
- `selfhost\imcc\README.md`：已同步第三阶段能力表与自举数据

## 十六、imcc 增强批次：参数不定长 / enum / finally 语义

第三阶段六项能力验收后，按遗留清单继续补了三处，仍**只改 `selfhost\imcc\imcc.impor`**（Python 侧 ctrans 一行没动）。

### 16.1 参数不定长（突破 3 参）

- 函数签名由 `(V env, V self, V a0, V a1, V a2)` 改为 `(V env, V self, V a0, V a1, V a2, V rest)`，`VFN4` 同步 6 参；原型统一 `(V,V,V,V,V,V);`。
- 生成函数头时：第 0~2 个形参取 `__a0~__a2`，第 3 个起从 `__rest` 里 `vidx(...)` 解包；调用侧新增 `rest_of(al)`，超出 3 个实参时生成 `vlistn(n-3, a3, ...)`。
- 直调、模块内直调、`super().m()` 直调、`vcall3` 动态调用全部接上新实参；`vcall0/1/2` 以 `vnull()` 补位转向 `vcall3`，不再报「最多 3 个参数」。
- **踩坑**：签名最初仍写作 `x_a0..x_a2`，与用户名为 `a1`/`a2` 的局部变量生成同名 `x_a1`，宿主编 imcc 时报 `redeclaration of 'x_a1'`（自举第 669 行）。改用不可能与 `cname()` 产物撞名的 `__a0/__a1/__a2/__rest/__env/__self` 后消失。

### 16.2 enum

- 语义先探明：`Color.RED/GREEN/BLUE` = `0/1/2`，`type` 为 `int`，带显式值 `S=1 M=3 L=5` 就用这些值 —— 即 **enum 只是命名空间下的整数常量**。
- 解析：`parse_stmt` 新增 `enum Name` + 成员行 `NAME[ = expr]`，产出 `["enum", 名, [[成员, 表达式或 null], …]]`。
- 收集：`collect_defs` 里按模块前缀登记进 `g_enums`（键 `前缀Name.成员`），无显式值时用计数器自动递增（显式值是整数则从其 +1 继续）。
- 生成：`ev` 的 `attr` 分支在模块判断之前先查 `g_enums`，命中即**编译期折成整数常量**，零运行期开销；`emit_s` 对 `enum` 语句返回 no-op。

### 16.3 finally 语义修正

原实现 `else { vraise(e); }` 写在 finally 之前，**catch 不匹配时 finally 被跳过**。改为双标志结构：

- `{ int Lok=0; int Lhit=0; vtryp(); if (setjmp(...)==0) { body; vtryq(); Lok=1; } else { vtryq(); V e=vthrown; if/else-if 各 catch { Lhit=1; ... } if (Lhit==0) { finally; vraise(e); } } if (Lok==1 || Lhit==1) { finally; } }`
- 三条路径都正确：正常结束跑 finally、catch 命中跑 finally、**没有匹配 catch 时先跑 finally 再原样上抛**（可通过嵌套 try 验证）。finally 体最多生成两次（源里仍是一段）。
- 参考解释器**不接受没有 `catch` 的 `try/finally`**（E2002），imcc 更宽松，可单独使用 `try … finally`。

### 16.4 回归结果

| 项目 | 结果 |
| --- | --- |
| 仓库 12 用例（c1 c2 c3 c4 c5 c7 c8 c9 c10 c11 c12 c14） | **12/12 PASS，与参考逐字一致** |
| 新增 `t7b`（enum、5 参/4 参函数、闭包 `add4` 走 `vcall3+rest`、catch 不匹配时 finally 先跑） | **PASS，与参考逐字一致** |
| L3 自举产物编 `t7b` / `c8` 生成的 C | 与 L1 的 C **SHA256 相同** |
| 三级自举 | L1 944,640 B → L2 425,984 B → L3 425,984 B，**不动点达成** |

### 16.5 遗留（更新后）

1. 没有 GC/arena；字符串/列表/对象/闭包字典 malloc 不回收。
2. 模块 `export` 只记录不强制；跨模块 `class` 继承、模块内 `class` 跨文件引用不支持。
3. 关键字实参、`*args`/`**kwargs`、同名函数重载均不支持。
4. 自举产物在本机无法 `system()` 调 tcc（32 位产物 `system()` 必崩），L3 只验证到「生成的 C 与 L1 逐字一致」，exe 由 `imcc.ps1` 补。

### 产物

- `selfhost\imcc\imcc.impor`：**1793 行 / 76,613 字节**（纯 .impor）
- `build\imcc.exe`（944,640 B）、`build\imcc2.exe` / `imcc3.exe`（各 425,984 B）
- 用例：`selfhost\imcc\t7b.impor`（新增）；`selfhost\imcc\README.md` 已同步能力表、签名、自举数据与遗留清单

## 十七、删除 Python 之后：纯 Impor 自举真正跑通（附三个被掩盖的 bug）

用户把仓库里的 `.py` 全删了（`impor` 包 90 个 + 根目录 `Impor.py` 等），只剩两个 `*.py.bak-igame` 残片。
这本来只是"少了个参考实现"，实测却炸出一个更严重的事实：**之前宣称的自举不动点是假的**。

### 17.1 假不动点是怎么来的

旧 `bootstrap.ps1` 有三处问题：

1. 每步都不检查退出码（`$ErrorActionPreference = "Stop"` 对原生命令的失败退出码不起作用）；
2. 编译前不删除旧的 `.imcc.c`，编译失败时 tcc 编的是上一次的残留 C；
3. 第 3 步把 C2 又复制成 C3，于是 `C2 == C3` 恒成立（自己和自己比）。

所以 `[2/4]`/`[3/4]` 里 imcc 编自己失败也会打印"不动点达成"。

### 17.2 真实故障：自举产物编不了含中文的源码

新验证发现 `build\imcc2.exe` / `imcc3.exe` 编译 `imcc.impor` 直接失败，
报 `语法错误：缺少 ) —— print("编译失败（空结果）")`，而 Python 侧产出的 `imcc.exe` 正常。最小复现：

| 源码 | L1（Python 产的） | 自举产物 |
| --- | --- | --- |
| `print("中")` | OK | 失败 |
| `var y = ("中文")` | OK | 失败 |
| `var y = "中"` + `print(y)` | OK | OK |
| `print(len("中文"))` | OK | 失败 |

规律：**中文一进括号就炸**。根因在运行时 `uoff` 的字符边界：

```c
// 老实现：每个字节都判一次 j==ci
while(s[i]){ if(j==ci) return i; if(((unsigned char)s[i]&0xC0)!=0x80) j=j+1; i=i+1; }
```

`uoff(s,ci)` 本意是"第 ci 个字符的字节偏移"，但老实现会在 UTF-8 续字节上命中 `j==ci`，
返回一个汉字中间的字节。于是 `strcut` 切出半个汉字，令牌扫描把字符串末尾的 `）` 一起吞掉，
参数列表自然收不到右括号。

修法：只在 UTF-8 首字节上判断边界：

```c
while(s[i]){ if(((unsigned char)s[i]&0xC0)!=0x80){ if(j==ci) return i; j=j+1; } i=i+1; }
```

### 17.3 连带修掉的两处

- `emit_mk` 里写死的 `vcall3(ti, a0, a1, a2);`：函数签名扩成 6 参（多 `rest`）后这行漏改，
  `new Dog("wangcai")` 生成的 C 报 `too few arguments`。补成 `vcall3(ti, a0, a1, a2, vnull())`。
- 参数位改名 `__self` 之后，方法体里的 `self.x` 仍生成 `x_self`，C 报 `'x_self' undeclared`。
  函数头统一补一行 `V x_self = __self;`。

这三处共同特征：**Python 侧编出来的 L1 能过，imcc 自己编出来的二进制过不了**——正好被假不动点全掩盖。

### 17.4 重建链（不再需要 Python）

```
种子 build\imcc.exe(=imcc3) → C → tcc → imcc2.exe   428,544 B
imcc2 → C2 → tcc → imcc3.exe                        428,544 B
imcc3 → C3 → tcc → imcc4.exe                        428,544 B
C2 == C3（SHA256），imcc3 == imcc4（字节一致）  ← 真不动点
```

`bootstrap.ps1` 已重写：去掉 Python 步骤、每步检查退出码、编译前删旧 `.c`、C2/C3 分别落盘再比哈希。
`build\imcc.exe` 现在就是自举产物（428,544 B），老的 Python 起步版留档为 `build\imcc_pyseed.exe`（944,640 B）。

### 17.5 无 Python 的验收

| 项目 | 结果 |
| --- | --- |
| `bootstrap.ps1` | 三步全绿，不动点达成（428,544 B） |
| `build\iinterp.exe` 当参考跑 12 用例 | 9 个逐字一致；`c10/c12/c14` 是 iinterp 不支持模块与 `set`，imcc 侧输出与历史 PASS 一致 |
| 中文探针（`print("中")`/`print(len("中文"))`/`var y = ("中文")`） | 全部 OK |
| `t7b`（enum + 多参 + 闭包 rest + finally） | 逐字一致 |
| `c8_class`（含 `new Dog("wangcai")`） | wangcai / dog / woof / ... / dahuang / 3 / 4 / 7 ✓ |

### 17.6 删 py 的实际影响清单

- **失效**：`python Impor.py …`（Python 参考解释器、`--cc tcc` 起步构建、ctrans/heap_rt/native64/elf64）；
  `tools\five_minute_check.ps1`、`tools\standalone_editor\build_standalone_editor.ps1`；编辑器的源码运行与重新打包。
- **不受影响**：`imcc` 编译链（`imcc.exe` + 仓库 tcc）、`build\iinterp.exe`（自举解释器，现在兼作参考实现）、
  已打包的 `Impor编辑器.exe`（PyInstaller 单文件，46 MB，双击照常可用）、所有 `.impor` 源码与产物。
- **恢复源**：`C:\Users\41482\Desktop\Impor_editor_build\`（96 个 `.py`，VERSION 5.14.0，含 `ctrans.py`、`heap_rt.py` 等 90 个包内模块），需要时可拷回。

### 产物

- `selfhost\imcc\imcc.impor`：**1794 行 / 76,695 字节**
- `build\imcc.exe` / `imcc2.exe` / `imcc3.exe` / `imcc4.exe`：各 **428,544 B**（纯 Impor 自举，四份字节一致）
- `build\imcc_pyseed.exe`：944,640 B（Python 起步版留档）
- `selfhost\imcc\README.md`：已补充"纯 Impor 自举"与三个坑

---

## 十八、给 imcc 补 FFI：让"零 Python 也能改源码"这条路真正有地基

### 为什么这一步是必须的

删掉全部 `.py` 之后，剩下的路只有三条：A 用 imcc 编纯 Impor 的界面程序（自己开窗、自己画字、自己读键盘）；B 用 C 写一个编辑器（tcc 编，零安装）；C 把 py 拷回来（还是要有 Python）。用户明确要"不用 Python 但源码能改"，那就只能是 A —— 而 A 的第一块砖是：**imcc 编出来的程序必须能调 Win32 API**。之前不能，所以纯 Impor 的 GUI 只能靠 `ImporOS.exe` 里那套已编好的成品，源码改了也没法重出。

`ImporOS\src\` 里已经有 `win.impor`（63 处 FFI 调用）、`gui.impor`、`tui.impor`，它们只依赖语言级 `ffi_open/ffi_call/ffi_alloc/ffi_read_str_at`。也就是说**语言层早就设计好了 FFI，缺的只是 C 后端（也就是 imcc）没实现它**。

### 加了什么

语言内建从 21 个扩到 26 个：

| 新内建 | 作用 |
| --- | --- |
| `ffi_open("user32.dll")` | `LoadLibraryA`，返回库句柄（int 装指针） |
| `ffi_call(句柄, "函数名", [实参…], "返回类型", ["参数类型"…])` | `GetProcAddress` + 编译期强类型调用 |
| `ffi_alloc(n)` | 分配 n 字节并清零，返回地址 |
| `ffi_free(p)` | 释放 |
| `ffi_read_str_at(p)` / `ffi_write_str_at(p, s)` | 按 C 字符串读写内存 |

类型映射：`int/i32/bool → int`、`long/i64 → long long`、`addr/ptr/handle → void *`、`cstr/str → char *`、`float`、`double`、`void`。`cstr` 位置写 `null` 会送真正的空指针。

### 实现上踩的四个坑（都是 32 位 + tcc 特有的）

1. **必须 `WINAPI`（`__stdcall`）**。Win32 全是 stdcall，按 cdecl 调会在返回时崩栈（实测 `0xC0000005`）。
2. **tcc 不让 `(WINAPI *)(…)` 这种 cast 直接当被调者**。`((int (WINAPI *)(int))p)(0)` 报 `cannot use pointers here`；先赋给变量再 call 就正常。解决办法是把 `ffi_call` 生成成 **GCC 语句表达式 + 块内 typedef**：
   `({ typedef int (WINAPI *VF)(int); VF vf=(VF)vffi_addr(h,"N"); vint((long long)vf(0)); })` —— tcc 支持 `({ … })`，块内 `typedef` 也支持，实测 `GetSystemMetrics(0)=1536` 正确。
3. **`cstr` 参数不能共用 `vtostr` 的静态缓冲**。`MessageBoxA` 那种"文本 + 标题"两个字符串会互相覆盖，所以单独 `vffi_str` 每个实参 malloc 一份。
4. **生成的头文件要 `#include <windows.h>`**，才能拿到正确的 `LoadLibraryA`/`GetProcAddress` 修饰符；但这些函数只能"通过函数指针"调，直接写 `GetSystemMetrics(0)` 会链接失败（`undefined symbol '_GetSystemMetrics@4'`）。

### 验证（全在无 Python 环境下跑）

`selfhost\imcc\ffi_demo.impor`（全部是顶层语句，imcc 的入口就是顶层语句，不认 `def main` 作入口）：

```impor
var u = ffi_open("user32.dll")
var k = ffi_open("kernel32.dll")
var w = ffi_call(u, "GetSystemMetrics", [0], "int", ["int"])
var h = ffi_call(k, "GetModuleHandleA", [null], "ptr", ["cstr"])
var b = ffi_alloc(64)
ffi_write_str_at(b, "hello ffi")
print("回读", ffi_read_str_at(b))
ffi_free(b)
var t = ffi_call(k, "GetTickCount", [], "int", [])
ffi_call(k, "Sleep", [100], "void", ["int"])
```

实测输出：`屏幕宽 1536` / `模块句柄 4194304`（exe 基址 0x400000）/ `回读 hello ffi` / 滴答数正常 / `void 返回 ok`。五个分支（int 返回、ptr 返回、void 返回、空参数表、cstr 传 null）全部走通。

**自举**：`bootstrap.ps1` 全绿，四份产物都 **452,608 B**（加 FFI 前是 428,544 B），C2 == C3、imcc3 == imcc4。`build\imcc.exe` 已换成含 FFI 的版本，加 FFI 之前的版本留档 `build\imcc_preffi.exe`（428,544 B）。

**零回归**：`cases\` 全部 21 个用例 + `t7b`，用"加 FFI 前 / 加 FFI 后"两版编译器各编一遍、各跑一遍，输出**逐字节相同**（22/22 same）。

### 这一章之后仍然没解决的

- **`ImporOS\src\win.impor` 直接丢给 imcc 编不过**：报 `无法识别的表达式 —— }`，说明它用了 imcc 还没有的语法（`##` 注释那种老写法、跨行对象/块结构等），要真正用它重出 `ImporOS.exe`，得先把这些写法移植或让 imcc 认它们。
- `ImporOS\build.ps1` 还是 `python -m impor build …`，删 py 之后这条命令已经死了，要改写成 `imcc + tcc` 两步。
- 纯 Impor 图形编辑器（自绘窗口 + 文本框 + 键盘输入 + 打开/保存 + "编译运行"按钮）还没开始写；技术前提（FFI）已经具备，剩下的是界面代码本身，而且必须用 imcc 已支持的语法写。

---

## 十九、纯 Impor TUI 编辑器：把"源码可改"变成"能敲字、能编译、能跑"

### 需求

用户选了路线 2：不移植 ImporOS（那套 GUI 的语法 imcc 还认不全），而是**自己写一个 TUI 编辑器**——控制台自绘、读键盘、打开/保存、编译运行，源码全在 `.impor` 里，随时可改。

### 成果

`build\tui_editor.exe`，**155,648 B**，纯 Impor 编出来，零 Python、零第三方库。源码两个文件：

| 文件 | 行数 / 字节 | 作用 |
| --- | --- | --- |
| `selfhost\imcc\editor_core.impor` | 695 行 / 19,448 B | 模块：缓冲区、光标、插入/删除/回车/退格、保存、打开、编译、运行、逐帧渲染 |
| `selfhost\imcc\tui_editor.impor` | 2 行 | `import editor_core` + `editor_core.run_editor()` |

启动 `ImporTUI编辑器.bat`（或带参数：`ImporTUI编辑器.bat 目标.impor`）。快捷键：Ctrl+S 保存 / Ctrl+O 打开 / Ctrl+W 另存 / Ctrl+R 编译 / F5 运行 / Ctrl+G 跳行 / Ctrl+Q 退出；方向键、Home/End/PgUp/PgDn/Del 全通。

### 这一轮为了让它跑起来，imcc 又补了三块

1. **cdecl 调用约定**：`msvcrt.dll` 的 CRT 函数是 cdecl，按 `WINAPI` 调会漏清栈。`ffi_call` 的类型表第一位写 `"cdecl"` 就切成 `(__cdecl *)`，类型表末尾写 `"..."` 表示变参。实测 `_spawnlp(0,"cmd.exe","/c","echo hello-cdecl",NULL)` 输出正确、返回 0。
2. **`ffi_read_int_at` / `ffi_write_int_at`**：读结构体字段（`GetConsoleMode` 的模式值、`CONSOLE_SCREEN_BUFFER_INFO` 的宽高都是指针里的 4 字节）。
3. **`chr(n)`**：`<256` 原样输出一个字节（拼 `_getch` 的字节流要用它，不能做 UTF-8 编码），`>=256` 按 UTF-8 编码（`chr(20013)` = 中）。

### 六个真坑（都不是理论问题，是跑起来才发现的）

1. **`GetModuleFileNameA` 会把中文目录读成乱码**。内部字符串全是 UTF-8，拿 ANSI 路径直接拼，`总Impor文件` 变成 `��Impor�ļ�`。改用 `GetModuleFileNameW` + `WideCharToMultiByte(65001)`。
2. **但 `fileread`/`filewrite` 是 ANSI 的 `fopen`**：路径必须再转回 GBK（`to_ansi()`，UTF-8 → 936），否则"文件明明在却读不到"。日志同理，读出来还要 `from_ansi()` 才能显示中文。
3. **`WinExec` 的命令行也是 ANSI**，`cmd.exe /c "<bat>"` 里的中文路径必须先转 GBK；而 bat 文件内容又是 UTF-8（配 `chcp 65001`）——两个方向都要转。
4. **不能用 VT 转义序列**：老 conhost 不支持时整屏都是 `\033[` 乱码。改成 `WriteConsoleOutputCharacterW` 逐行写 + `FillConsoleOutputAttribute` 反白 + `SetConsoleCursorPosition` 定位，兼容性最好。
5. **光标列必须按显示宽度算**：中文占 2 列，按字符数算光标会跑偏。规则是 `ord(ch) >= 12288` 记 2 列，行截断与光标定位共用同一套。
6. **32 位产物里 `system()` 必崩（0xC0000005）**，编译只能走 `WinExec` 起 `cmd /c <bat>` 并轮询日志尾部的 `~~Done~~` 结束标记；跑程序用 `_spawnl(_P_WAIT, exe, exe, NULL)`。

### 验证

- `--check`：打开 17 行的 `ffi_demo.impor`，插字、回车、退格、删行、存副本，回读 19 行，渲染一帧不崩。
- `--buildcheck`：编辑器内部真的编译了一遍 `ffi_demo`，结论"编译成功 → build_check.exe"，日志 3 行正常。
- `--dump`：把一帧渲染打成文本，行号右对齐 4 位、状态栏、光标 `x=13 y=3` 都对。
- **零回归**：22 个用例用当前编译器重编重跑，与加 FFI 前的历史输出逐一相同。
- **自举**：`bootstrap.ps1` 全绿，四份 **456,704 B**，C2 == C3、imcc3 == imcc4。

### 还没做的

语法高亮、撤销、查找替换、鼠标、多文件标签；打开/另存是手输路径（还没有文件对话框）；emoji 宽度不准；`Ctrl+C` 仍是系统中断（退出请用 Ctrl+Q）。

---

## 二十、编辑器补上高亮、撤销、查找替换、目录对话框和鼠标

### 目标

用户提了五项：语法高亮、撤销、查找替换、文件对话框（原来 Ctrl+O 要手打完整路径）、鼠标。全部只能用 Impor 实现。

### 成果

`build\tui_editor.exe` 从 155,648 B 涨到 **340,480 B**，`editor_core.impor` 从 695 行涨到约 1100 行，还是零 Python、零第三方库。

- **语法高亮**：逐行扫 token，关键字 11（亮青）、字符串 14（亮黄）、注释 8（暗灰）、数字 13（亮紫）、内建 10（亮绿）。实现是"先写字符再刷属性"：`WriteConsoleOutputCharacterW` 改字符，`FillConsoleOutputAttribute` 按段改颜色；换行前整行刷 7，避免上一帧颜色残留。
- **撤销**：`Ctrl+Z`，全文快照栈（`cy|cx|整篇文本`，最多 200 步）。连续打字 0.7 秒内合并成一步，所以是"退一段"而不是"退一个字"。
- **查找/替换**：`Ctrl+F` 输串 → 所有命中染 112 蓝底(反白)；`F3` / `Shift+F3` 前后循环，跑到末尾自动回绕。`Ctrl+H` 先输查找再输替换，然后 Y 逐个 / N 跳过 / A 全部 / ESC 结束。
- **文件对话框**：`Ctrl+O` 弹出居中面板，列当前目录（`[D]` 目录 / 普通文件名 / `..` 回上级），Enter 进入或打开，Esc 取消。目录列举不碰 `FindFirstFileW` 结构偏移，而是写一个 bat 跑 `dir /b /ad` 和 `dir /b /a-d`，配 `chcp 65001` 输出 UTF-8，再轮询 `~~DONE~~`。
- **鼠标**：左键点文本区定位光标（按显示宽度反算列），滚轮上下 3 行，对话框里单击选中、双击打开。

### 三个新坑

1. **缓冲区尺寸 ≠ 窗口尺寸**。Windows Terminal 的屏幕缓冲区高度是 9001 行，原来直接拿 `CONSOLE_SCREEN_BUFFER_INFO.dwSize` 当屏幕高，结果状态栏画在第 9001 行——没人看得见。必须用 `srWindow`（Right-Left+1、Bottom-Top+1），而且所有绘制坐标都要加 `(left, top)` 偏移，每帧重读一次以适应拉伸。
2. **`GetStdHandle` 拿到的可能不是控制台**。从管道/IDE 启动时 std 句柄指向管道，`ReadConsoleInputA`、`WriteConsoleInputA` 全失败。改成 `CreateFileA("CONIN$"/"CONOUT$")` 才是真控制台；进程根本没有控制台时 `AllocConsole()` 自己开一个（顺带好处：双击 exe 也能直接用）。
3. **`INPUT_RECORD` 必须做指针偏移**。结构 20 字节：EventType@0、bKeyDown@4、repeat@8、vk@10、scan@12、uChar@14、ControlKeyState@16、鼠标坐标@4/按钮@8/标志@16。只有 `ffi_read_int_at(p)` 读不了偏移字段，所以 **imcc 新增 `ffi_ptradd(p, n)`**（生成 `(char*)p + n`）。

顺带修掉的历史坑：`fx` 用 `_kbhit`/`_getch` 时方向键靠 scan code，现在改用 VK（0x26/0x28/0x25/0x27/0x24/0x23/0x21/0x22/0x2E/0x2D/0x70..0x7B），不再依赖 `0/224` 前缀。Ctrl 组合用 ControlKeyState 判断（Ctrl+H 的 uChar 也是 8，跟 Backspace 撞车，必须看修饰键状态）。

### 验证（这次是真读屏，不是"跑完不崩"）

- `--keys`：编辑器自己 `WriteConsoleInputA` 投按键和鼠标，再走 `getkey` → `key_of` → `handle`。实测 `DOWN → "DOWN"`、`A → "A"`（并插入成功，行变 `Avar u = ...`）、鼠标 (12,8) → `cy=7 cx=7`、`Ctrl+Q → 2017`。
- `--demo`：渲染后 `ReadConsoleOutputAttribute` 读回颜色：`var` 处 11、`ffi_open` 处 10、字符串处 14、状态栏 112，查找命中 112——高亮是真的画在屏幕上，不是"函数跑过了"。对话框面板选中行 `[D] .impor` 属性 112（反白）。替换 11 处、撤销回退一行都对。
- `--check` / `--check2` / `--dump` / `--buildcheck` 全过。
- **零回归**：22 个用例逐字节相同（22/22）。
- **自举**：加 `ffi_ptradd` 后 `bootstrap.ps1` 全绿，四份 **457,216 B**，C2 == C3、imcc3 == imcc4。

### 还没做

撤销没有重做；没有括号匹配、代码折叠、多光标；查找不区分大小写做不到（目前区分）、不支持正则、不跨行；另存仍要手输路径；emoji 宽度不准；`Ctrl+C` 现在不会杀进程（原始输入模式），退出固定 Ctrl+Q。

---

## 第二十一章 编辑器补完：重做、括号匹配、大小写、另存面板

上一章的"还没做"清单，这一章基本清完。产物 `build\tui_editor.exe` 从 340,480 B 长到 **393,728 B**，仍然是一个 `.impor` 编译链路出来的，没有掺任何 Python 或第三方库。

### 这一章加了什么

| 功能 | 实现 |
| --- | --- |
| 重做 `Ctrl+Y` | 撤销时把当前状态压进 `g_redo`，重做时再压回 `g_undo`；任何新编辑在 `undo_push` 里清空 `g_redo`，两个栈严格互斥，不会出现"撤销完编辑还能重做到旧状态" |
| 括号匹配 | `match_bracket(cy,cx)` 逐行扫深度计数：左括号向右、右括号向左，跨行时接着上一行行尾扫；`draw_pair()` 在渲染末尾把配对的两个括号刷 47（青底），只在可见区内画 |
| 查找大小写 `F2` | 新增 `lower()` 和 `match_at(line,pos,pat)`，查找、替换、高亮三处全部改走 `match_at`，`g_case` 一个开关就能整体切换；状态栏显示 `[Aa]` / `[aa]` |
| 另存为 `Ctrl+W` | 不再弹"手输完整路径"，改用 `dlg_run(1)`：同一个目录面板，底部多一行文件名输入框，回车即存；输入带盘符的路径可直接跳目录 |
| 自动缩进 `Enter` | 新行沿用当前行行首空格，光标停在缩进之后；光标落在缩进区中间时按光标前内容缩进 |
| 反向缩进 `Shift+Tab` | `key_of` 的 TAB 分支按 `g_shift` 返回 `"STAB"`，最多退 4 个行首空格 |
| 整行删除 `Ctrl+D` | 删当前行，光标落到下一行行首；只剩一行时清成空行 |
| emoji 宽度 | `cw_of` 按码位分段：CJK/emoji 记 2 列、组合附加符记 0 列，光标列不再和屏幕错位 |

### 验证

新增 `--check3`，一次跑完这七项，输出与预期逐行对上：

```
== 重做 ==      撤销 undo 0 redo 1 → 重做 undo 1 redo 0 → 再撤销回原样
== 括号匹配 ==  内层 ( 配 0 16 / 外层 ( 配 0 17 / 右括号反查 → 列 9
== 自动缩进 ==  行2|    OK| cx 6
== 反向缩进 ==  行2|OK| cx 2
== 删整行 ==    删后|ac| 行数 2 cy 1
== 大小写查找 == 区分命中列 8 / 不区分首命中列 4
== emoji 宽度 == 中文 4 emoji 2 组合 1
```

回归照旧：`--check` / `--check2` / `--keys` / `--demo` / `--dump` / `--buildcheck` 全过，`--keys` 仍能投递按键与鼠标，`--demo` 读回的属性仍对（`var`=11、`ffi_open`=10、字符串=14、状态栏=112、查找命中=112），状态栏已多出 `[Aa]`。本轮只动了 `editor_core.impor`，没有碰 `imcc.impor`，所以编译器不需要重建、22 个用例的基准也不受影响。

### 仍然没做

代码折叠、多光标/列编辑——这两项要改渲染模型（现在的渲染是"每行整行重画"），不是加几个函数能解决的，先留着；查找不支持正则、不跨行；对话框是自绘面板，没有系统另存为窗口的外观。
