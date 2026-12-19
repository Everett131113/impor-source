<!--compact:start-->
## 4. 内建函数白名单

下面 77 个是**在原生实现里逐个跑过**的（2026-12-19）。名字写错不会自动纠正，报 E1099「C 后端不认识这个内建函数」。

**数值**：`abs div min max round floor ceil clamp sign sum_arr max_arr min_arr pow sqrt`
**转换**：`type str to_str int to_num num chr ord`
**容器**：`len list dict arrappend arrpop arrfind arrsort arrcount arrrev arrinsert arrremove arrdup`
**字符串**：`strsplit strjoin strreplace strfind strcount strstart strend strlines trim upper lower strpad strcut`
**迭代**：`range enumerate map filter any all`
**文件**：`fileread filewrite fileappend filelines fileexists filelist filemkdir filesize open`
**环境与进程**：`getenv args system exit input`
**测试**：`expect`
**其他**：`print sleep now clock randi seed hash json_encode json_decode`

签名要点（实测，写错会静默算错或 E1099）：

- `pow(a, b)` / `sqrt(x)` **返回 float**：`pow(2, 3)` 是 `8.0`，不是 `8`；`num("3")` 返回 int `3`
- `round(x)` 四舍五入、正好的 `.5` 一律**向上**，返回 int（`round(2.5)`=3、`round(-2.5)`=-2）；`round(x, n)` 保留 n 位小数、**一定返回 float**（`round(2.567, 2)`=2.57、`round(2.5, 0)`=3.0、`round(2, 2)`=2.0），n 为负就舍到十位以上（`round(1234, -2)`=1200.0）
- `map(fn, 数组)` / `filter(fn, 数组)`：**函数在前、数组在后**；`any(数组)` / `all(数组)` 只收数组（传函数报 E1002）。`fn` 可以是 `def` 名，也可以是 `lambda x: ...`
- `expect(actual, expected)` 是**相等断言**，不是 `(条件, 消息)`：不等才报 E1007，消息里写「期望 <expected>，实际 <actual>」。想断条件就写 `expect(x > 0, true)`
- `getenv(name)` 变量不存在返回 **nil**（不是空串）；要默认值用 `getenv(name, "默认")`
- `args()` 返回脚本参数列表（`args()[0]` 起，不含脚本名）；`exit(n)` 直接以 n 退出；`input("提示")` 读一行；`system(cmd)` 跑命令、子进程输出直通、返回退出码
- `filesize(path)` 返回字节数；`filelist(dir)` 返回该目录下的名字列表；`filemkdir(path)` 建目录（已存在不报错）
- `open(path)` 返回 File，用 `f.read()` 读全文；写文件更简单的是 `filewrite(path, 文本)`
- `fileappend(path, 文本)` 追加到文件末尾（文件不存在就新建），返回 `true`，和 `filewrite` 一样一次写一段，不用自己拼全文
- 时间：`clock()` 是**进程启动以来的秒数**（浮点，实测 0.003 这类小值）；`now()` 返回**格式化字符串**（`Sat Dec 19 18:51:32 2026`），不是时间戳，别拿它做减法；`sleep(n)` 睡 **n 秒**（`sleep(120)` 是两分钟不是 120 毫秒）

**根本不存在**（调用报 E1099）：`float` `is_num` `append` `push` `zip`——列表追加用 `arrappend(xs, v)`，两个列表配对遍历就老老实实按 `range(len(xs))` 取下标。

`list` 的三种用法：`list()` 空表、`list(n)` 得到 n 个 0、`list(a, b, c)` 依次装入；复制一份现有列表用 `arrdup(xs)`。

`dict` 的全部用法：`dict()` 空字典、`dict("a", 1, "b", 2)` 成对装入（参数奇数报 E1002）。读写 `d["k"]` 或 `d.set(k, v)` / `d.get(k, 默认)`；`d.has(k)`、`len(d)`、`d.keys()`、`d.values()`、`d.items()`、`d.remove(k)` 都在；遍历写 `for k in d.keys()`。用 `d["k"]` 读缺的键报 **KeyError（E1004）**，要默认值就用 `d.get(k, 0)`。
<!--compact:end-->

> 需要「退出码」用 `exit(n)`。脚本参数用 `args()`。历史上这两条曾被标成「未实现」，2026-12-19 实测都已可用。

---
