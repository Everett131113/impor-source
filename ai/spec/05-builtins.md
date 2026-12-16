<!--compact:start-->
## 4. 内建函数白名单

下面 62 个是**在原生实现里实测可用**的。名字写错不会自动纠正，直接 E1008「不存在」。

**数值**：`abs div min max round floor ceil clamp sign sum_arr max_arr min_arr`
**转换**：`type str to_str int to_num chr ord`
**容器**：`len list arrappend arrpop arrfind arrsort arrcount arrrev arrinsert arrremove arrdup`
**字符串**：`strsplit strjoin strreplace strfind strcount strstart strend strlines trim upper lower strpad strcut`
**迭代**：`range enumerate zip map filter any all`
**文件**：`fileread filewrite filelines fileexists`
**其他**：`print sleep now clock randi seed hash json_encode json_decode`

**原生未实现**（名字存在但一调用就报「尚未在原生解释器中实现」）：
`exit` `args` `input` `expect` `system` `filelist` `filemkdir` `filesize`

**根本不存在**（E1008）：
`pow` `sqrt` `float` `dict` `num` `is_num` `append` `open`

`list` 的三种用法（2026-12-14 两后端已对齐）：`list()` 空表、`list(n)` 得到 n 个 0、`list(a, b, c)` 依次装入；要复制一份现有列表用 `arrdup(xs)`。
<!--compact:end-->

> 需要「退出码」时不要用 `exit`，让脚本自然结束。需要命令行参数时目前没有 `args`，把参数写成脚本顶部的常量。

---