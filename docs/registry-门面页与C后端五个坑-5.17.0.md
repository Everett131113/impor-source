# 官方源门面页：用 Impor 自己生成，以及 C 后端的五个坑

版本：Impor 5.17.0 · 日期：2026-12-20 · 范围：`tools\registry_site\build.impor` → `dist\registry\index.html`

## 一、为什么做这件事

源已经上线两个月（`everett131113.github.io/Impor/registry`，17 个包，`index.txt` 一份 txt 一份 json 齐平），但访客打开 `registry/` 看到的是 GitHub 的文件列表：一堆目录名、一堆 zip。没有人能从这个页面知道"哪个包能干什么"。

npm 有网页，Impor 没有。补这一块有两条路：写一个静态 HTML 手工维护，或者**用 Impor 自己生成**。选后者，因为这一页本身就是"Impor 能当前端"的证据 —— 如果门面页要 Node 才能构建，那说"零依赖"就还是空话。

## 二、生成器长什么样

```
impor run tools/registry_site/build.impor        # 在 SDK 根目录
→ 写出 dist/registry/index.html：12456 字节，17 个包
```

输入（都在 `tools\registry_site\`）：

| 文件 | 大小 | 作用 |
| --- | --- | --- |
| `index.txt` | 1,756 B / 19 行 | 权威索引，`包名\|版本\|sha256\|相对路径`，前两行是 `#` 注释 |
| `names.txt` | 1,214 B / 18 行 | `包名 · 一句话说明`，给卡片补描述 |

输出：单文件 `index.html`（12,456 B），暗色卡片网格 + 版本徽章 + 每卡一条 `impor pkg install <包名>`（点击复制）+ sha 前 12 位 + 搜索框。CSS 全内联，JS 40 行原生代码，只有两件事：`input` 事件过滤卡片、`click` 事件写剪贴板。

只 import 两个自家包：`webkit`（`html_escape`）、`filekit`（`join`）。没有第三个依赖。

**为什么输入放 `tools\registry_site\` 而不是 `dist\registry\`**：构建中途 `dist\registry\` 整个目录消失过一次（原因未查，那台机器 360 + Defender 常驻）。索引权威本来就在线上，所以把两份输入从线上用 base64 接口取回来固化在这里，生成器对 `dist` 只剩"写产物"一个依赖。

## 三、五个坑（现象 / 为什么 / 修复）

### 坑 1：`replace` 也是 native-only

**现象**：`replace(s, "|", "/")` 报 `E1099 C 后端不认识这个内建函数 "replace"（3 个实参）`。

**为什么**：内建函数分两套。native64 解释器（`impor_native.exe` 直接跑 `.impor`）有一套完整内建；`impor run` / `impor build` 走 C(tcc) 后端，只有其中一部分。目前实测的 native-only 名单：**`say`、`f_split`、`f_strip`、`f_startswith`、`replace`**。

**修复**：库和应用代码一律用纯 Impor 实现。`std\strx.impor` 里已经有 `split_lines` / `strip_all` / `join_lines` / `dedent_lines` 的纯 Impor 版本，可以直接用；本生成器更进一步，全部自己手写（见坑 2）。

### 坑 2：函数返回列表 → 链接失败

**现象**：把按分隔符切分的函数写成返回列表：

```
def split_sep(s, sep)
    var out = []
    ...
    return out

var parts = split_sep(ln, "|")
```

C 后端吐出来的不是语法错，而是：

```
error: implicit declaration of function 'rt_gc_add_root' [-Wimplicit-function-declaration]
  rt_gc_add_root(&g_a);
```

**为什么**：只要把"函数返回值"绑到变量上并且值的类型是列表，生成的 C 代码就要给这个变量注册 GC root，而 C 后端运行时里没有 `rt_gc_add_root` 这个符号。字符串返回值不受影响（`find_desc` 返回字符串就一直正常）。

**修复**：这个生成器里**一个列表都不建**。整个 `index.txt` 用双指针流式扫描：一个 `while` 走字符，遇 `|` 就换列（`col` 0→1→2→3），遇 `\n` 就落一张卡片，状态全在标量里。

### 坑 3：`not` 对函数返回值失效

**现象**：`if not has_pre(cur, "#")` 恒为真，注释行也被当数据行。输出 18 个包，多出来的那个 `data-n` 是 `# 包名`。

**为什么**：同一个坑之前在 `return d >= 0` 上出现过（布尔不能当 1 用）。`not` 作用在函数返回值上时，C 后端拿不到真实的 0/1。

**修复**：写成显式比较 `if has_pre(cur, "#") == 0`。之后正是 17。

### 坑 4：判断"整行是注释"要用第一段

**现象**：坑 3 修完还是 18 个包。

**为什么**：我把判断放在了行尾 —— 此时 `cur` 里装的是第 4 段（路径），不是整行开头。`has_pre(路径, "#")` 当然永远为假。

**修复**：改成用第一段 `nm` 判断：`if has_pre(nm, "#") == 0`。这条和坑 3 叠在一起，才让"多一个包"的现象看起来像 `not` 的问题。

### 坑 5：`gh api` 取文件只有 base64 一条路干净

**现象**：`gh api repos/.../contents/registry/index.txt -H "Accept: application/vnd.github.raw" | Set-Content -NoNewline` 得到的文件是 1,738 B / **LF=1** —— 19 行被压成 1 行。生成器只读到一行，输出"0 个包"，4337 B。

**为什么**：管道 + `Set-Content` 对"多行字符串"的处理不可靠，`-NoNewline` 又把唯一的分隔吃掉；随后 `Replace("\r\n","\n")` 也无从下手。

**修复**：

```
$b64 = (gh api "repos/<owner>/<repo>/contents/registry/index.txt" --jq .content) -join ''
$b64 = $b64 -replace '\s',''
[System.IO.File]::WriteAllBytes($path, [Convert]::FromBase64String($b64))
```

得到 1,756 B / LF=19，与线上逐字节一致。校验方式不是"看着像对的"，而是数 `0x0A` 的个数。

## 四、验收数据

| 项目 | 结果 |
| --- | --- |
| 生成 | `12456 字节，17 个包`，退出码 0 |
| 卡片数 | 17（正则 `<article class="card"` 计数） |
| 占位说明 | 0（说明全部来自 `names.txt`，没有落到"（源上还没写说明）"） |
| 搜索 `json` | 1 / 17（jsonx） |
| 搜索 `web` | 1 / 17（webkit） |
| 清空搜索 | 17 / 17 |
| 控制台 | 零 error |
| 本地 `file://` | 渲染正常，标题「Impor 官方源 · 17 个包」 |
| 线上 | `https://everett131113.github.io/Impor/registry/index.html` → 200 / 12,456 B / 17 卡片，commit `966d2fde`，Pages 约 12 秒生效 |

复制按钮的行为：先试 `navigator.clipboard.writeText`，失败退 `document.execCommand('copy')`，两者都不行才显示"请手动复制"——**成功才显示"已复制"**，不做假反馈（这一条是 8.13 那个"伪造证据"bug 的直接教训）。

## 五、限制

- 页面只有三件事：列表、搜索、复制安装命令。没有包详情页，点"下载 zip"就到底了。
- 搜索是前端字符串匹配（包名 + 说明），不支持标签检索；包上千个时得换分页或服务端过滤。
- 说明文字来自 `names.txt`，那是手工维护的；`index.json` 里的 `description` 字段还没被这个生成器读。
- 页面不含"怎么投稿"的完整流程，只链到 `README.md`。

## 六、复跑

```
cd <SDK 根>
impor run tools\registry_site\build.impor
# 期望：写出 dist/registry/index.html：12456 字节，17 个包
```

改了索引或说明后重跑，字节数会变；要核对是否还是 17 个包，看打印里的数字，别只看退出码。
