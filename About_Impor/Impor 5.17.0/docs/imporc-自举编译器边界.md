# imporc 自举编译器的真实边界（2026-12-05 实测）

`imporc.exe`（`bootstrap/imporc.impor` 自举产物，`imporc version` 自报 **v5.17.2 · 子集模式**）
经常被当成"第三个后端"。它不是——它读的是**另一套方言**。这份文档只记录可复现的实测结果，
用来回答两个问题：能不能让它共享 `impor check-types` 那套门禁；它给出的结果能不能和解释器比。

**2026-12-05 进展（第一步已完成）**：它现在认 `var x: int` 这类类型注解了，
包括 `def f(a: int, b: int) -> int` 这种多参数标注的函数。下面第一节的表格已按新结果更新，
重建与验证过程在第五节。

复现方式：`imporc.cmd build 文件.impor -o 产物.exe`，对照组 `python Impor.py run 文件.impor`。
两个命令都**不要**接管道再取退出码（管道会改写退出码，见 `docs/保留字兑现表.md`）。

## 一、语法层：注解已通，剩下的仍是方言差异

| 写法 | imporc v5.17.2 | 解释器 / C 后端 |
|---|---|---|
| `var n: int = 2` | ✅ 支持（注解擦除） | 正常，注解参与检查 |
| `var x: int`（不带初值） | ✅ 支持 | 正常 |
| `class A` 里 `var k: int = 3` | ✅ 支持 | 正常 |
| `def f(a: int, b: int) -> int` | ✅ 支持 | 正常 |
| 中文标识符 `var 名字 = 7` | 语法错：`无法识别的语句 [ 字 ]` | 正常 |
| `interface S` + `implements` | 语法错：`意外的缩进开始` | 正常（缺方法会被拦） |
| `print("abc"[1])` 字符串下标 | 语法错：`期望 ) 实际 [` | 正常，输出 `b` |
| `var a = [1,2,3]` + `a[1]` | 支持 | 支持 |
| `var d = {"a":1}` + `d["a"]` | 支持 | 支持 |
| 字符串插值 `"{n}"` | 支持 | 支持 |
| `new A().方法()` | 支持 | 支持（5.17.1 修的） |
| `try` / `catch Type err` | 支持 | 支持 |

注解这一层通了之后，剩下的差距是**中文标识符 / interface / 字符串下标**三类语法，
以及下一节的求值顺序。类型门禁要"共享"，仍然得先补齐前两类——门禁的前提是能解析出变量和类型，
而中文名变量它连行都读不进去。

## 二、语义层：有一处会**悄悄给不同答案**

```
def g(x)
    print(x)
    return x
print(g(1), g(2))
```

- `imporc` 产物：`1` / `1 2` / `2`
- 解释器与 C 后端：`1` / `2` / `1 2`

实参求值顺序与外层打印时序都和 5.17 的口径相反。这正是 5.17.1 在 `ctrans` 里修掉的那类
"C 实参求值顺序未指定"的坑，`imporc` 的代码生成里还留着。**这条比缺功能严重**：rc=0、
输出看着正常，只有和解释器逐字节比对才看得出来。

## 三、它自己的产物质量

用 gcc 编译 `imporc` 生成的 `out2.c`，每次都会带两条固定警告：

```
out2.c:2724: warning: assignment makes pointer from integer without a cast
out2.c:2777: warning: assignment makes pointer from integer without a cast
```

指针与整数互转，32 位产物（内置 tcc）能跑，64 位下值得单独核一遍。

## 四、要它"和别的后端一样"，先做哪一步

按代价从低到高：

1. **别把它当后端。** conformance 的第三路只说明"它自己的子集内自洽"，不代表"和解释器同语言"。
   现在 100 个用例都能过，是因为用例都写在双方的交集里——交集之外没有闸门。
2. **让它先读懂 5.17 的注解语法**（词法 + 一条 `var x: T` 的产生式），才有资格谈门禁。
   这一步改 `bootstrap/imporc.impor`，用 `bootstrap/rebuild_imporc.py` 重建（种子是
   `imporc_seed_v214.exe`，只认旧方言，改动必须写在旧方言能力范围内）。
3. **补求值顺序**：把调用点的实参先求值进临时数组，再传参——和 `ctrans._arg_seq_init` 同一套做法。
4. 最后才是共享类型检查：到那时 `imporc` 已经能产出与解释器一致的 AST 口径，
   检查器可以直接复用 `impor/typecheck.py` 的规则表（或干脆由 `impor` 生成 `.c` 喂给它）。

在第 3 步和"中文标识符"没做完之前，`imporc` 的正确用法是：**只用来复现"能不能编译出自己"这件事**，
不用来验证语言语义。

## 五、第一步是怎么做的（2026-12-05）

改的是 `bootstrap/imporc.impor` 三处，全部只在旧方言能力范围内（种子只认旧写法）：

1. **语句级 `var`**：读到名字后若遇 `:`，就按"跨行为界"把注解跳掉——遇到 `=` 停，
   或者遇到换行就停（这样 `var x: int` 不带初值不会吞掉下一行）。
2. **类字段 / struct 字段**：同一套跳过逻辑各补一份。
3. **函数预扫描的参数计数**（真正的那颗雷）：预扫描原来逐个逗号数参数，
   `def g(a: int, b: int)` 在它眼里是 1 个参数 → 前向声明是 `c_g(Val p0)`、
   定义是 `c_g(Val p0, Val p1)`，gcc 直接报
   `error: incompatible types for redefinition of 'c_g'`。现在数参数时也跳过注解。

重建链路（无 `imporc_seed_v214.exe` 时走 Python 后端那条）：

```
python bootstrap/build_with_python.py --install     # impor/imporc.exe  1,037,824 → 747,520 字节
```

自举闭环复验（种子 → A → B → C → D，三代 C 产物逐字节比对）：

| 代 | 由谁产出 | out2.c |
|---|---|---|
| A | `impor/imporc.exe`（新装） | 357,309 字节 |
| B | A 的 C 用 gcc -O0 编出 | — |
| C | B 编译种子 | 357,309 字节，SHA256 与 A 相同 |
| D | C 编译种子 | 357,309 字节，SHA256 与 C 相同 |

即 A == B == C（三代逐字节一致），自举成立。旧二进制备份在
`bootstrap/imporc_prev5171.exe`（1,037,824 字节，v5.14.0 报版），要回滚直接覆盖
`impor/imporc.exe` 即可。

坑：直接在本机 PowerShell 里调 gcc 会**静默失败**（rc=1、无任何输出、不产 exe），
把 `C:\Program Files (x86)\Dev-Cpp\MinGW64\bin` 加进 `PATH` 就好——gcc 需要能找到自己的
cc1/as/ld。`cc64.bat` 靠 `where gcc` 判断，所以走 imporc 时不受影响。