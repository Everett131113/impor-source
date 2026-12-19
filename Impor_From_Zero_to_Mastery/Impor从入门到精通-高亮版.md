# Impor (I++) 从入门到精通

> 适用版本 5.17｜25 章 + 3 篇番外 · 21 篇附录｜书中全部示例代码已在本机实测通过

## 前言

先说结论：Impor 这门语言，一周能把语法学完，但它的工程面足够你折腾半年。

它是一门动态类型的脚本语言，语法骨架接近 Python，血脉里却带着 C 的执念。作者把它定位成"能自己长出编译器"的语言——它有解释器，也有 C 后端、纯机器码后端、字节码虚拟机和 WebAssembly 后端；它的标准库、包管理器、LSP、自举编译器，都是一行行 `.impor` 写出来的。

所以这本教程不打算只教你"怎么打印一个 hello"。它按一条真实的成长路线铺开：

第一部分解决"跑起来"，认识四种启动方式，学会读报错。第二部分解决"写得动"，值、运算符、分支、循环、函数、容器，学完能写一两百行的实用脚本。第三部分解决"写得稳"，类、异常、模块、项目结构、包管理，学完你的代码别人能接着改。第四部分解决"写得快、写得对"，标准库、文件与数据、并发、工具链。第五部分解决"改得动"，七种跑法、C 互操作、解释器源码与自举，学完你能给这门语言加一个特性，并让它通过门禁。第六部分解决"查得准"，55 个关键字一章一个，逐个标明在 5.17 上能跑还是不能跑、不能跑怎么绕。

### 这本书里有几个"人"

一门语言有六个后端，光看名字看不出区别。给它们起个外号，后面就好聊了。这套外号全书通用。

| 外号 | 真身 | 性格 |
|---|---|---|
| 老解 | 解释器（`run`） | 什么都会，就是慢半拍。语义以他为准，谁跟他不一样谁就是 bug |
| 小C | C 后端（`build`） | 死板但可靠。只肯干自己会的活，不会的当场拒绝，绝不糊弄 |
| 铁匠 | gcc | 力气大，能打 64 位的精品，就是慢，还得先请到场 |
| 搬砖工 | tcc | 随身携带随叫随到，但只会做 32 位的活 |
| 机器匠 | Native64（`native`） | 不借任何工具，自己搓机器码和 PE 头，只接标量活儿 |
| 字节码君 | NVM（`vm`） | 背着一箱 `.ibc` 到处走，没有 Python 也能开张 |
| 瓦片工 | WASM（`wasm`） | 专门把代码铺进浏览器 |

记住这张表，第 14 章会感谢现在花的两分钟。

除了工具，书里还有几个人会反复出现。他们不是修辞，是把"谁踩了什么坑"讲清楚的办法：

| 谁 | 身份 | 在书里干什么 | 主要在 |
|---|---|---|---|
| 我 | 作者 | 每章开头的"事件"都用第一人称讲，包括半夜改 bug 那段 | 全书 |
| 老周 | 机房负责人 | 派活、补一句把事定住的话，偶尔问一个让人闭嘴的问题 | 第 0 章起，多见于各章"事件" |
| 阿哲 | 同机房的同学 | 撞坑的那类人：双击没反应、不服气、问"凭什么我的不行" | 第 1、14 章 |
| 小满 | 同机房的同学 | 常常是"另一个入口"的人：用系统里的 `impor`，撞上 E1015 | 第 1、9 章 |
| 阿澄 | 番外一里的女孩 | 不会写程序，只想让爷爷每天听一句不一样的话 | 番外一 |
| 苏老师 | 番外二里的老师 | 乡镇小学，三十二位旧机，做了一台抽签筒 | 番外二 |
| 陆师傅 | 番外三里的网管 | 网吧夜班，写下第一封不是来骂人的信 | 番外三 |
| 学弟 | 第 18 章 | 让作者讲 div，反过来把作者的漏洞问出来 | 第 18 章 |
| 老解 | 见上表 | 六个后端里唯一的"语义标准"，谁跟他不一样谁就是 bug | 全书 |

前四个是同事，后三个是用户。这两拨人在书里的作用是相反的：同事证明"这门语言会怎么咬人"，用户证明"它被咬完之后还能干什么"。

### 怎么读

每一章开头都有一件真事：某天谁写错了什么、错在哪儿、后来怎么发现的。它不考你，只是让你带着具体的问题往下读——先知道"这东西会怎么咬人"，再看它为什么长这样。

每一章末尾都有"过关标准"。别用"读完了"判断自己学会了，用"能不能不看示例把代码写出来"判断。写不出来就回去抄一遍——抄不是笨办法，是让手指记住语法。

书里的代码块都能直接存成 `.impor` 文件运行。标着"输出"的段落是真实运行结果，不是示意。标着"坑"的段落是实测踩出来的，跟部分旧文档的写法不一致时，以本书为准。

有一句话要提前说：这门语言里存在"文档说行、实际不行"的地方。遇到时不用怀疑自己，翻附录 E，那二十七条都是现场记录。

零基础可以先走这条线：**第 0 章 → 附录 I → 第 1 章**。第 0 章不讲语法，只教你在黑窗口里站对地方、读完一条报错；附录 I 是术语翻译表，一个词一句话。报错读不明白时翻附录 J，十条必撞的报错都配了原文和处方。
### 有一份判卷纸在等你

看书最容易产生一种错觉：每一行都看懂了，合上书什么也写不出来。这不是你笨，是因为"看懂"和"会写"用的是两种能力，前者靠读，后者只能靠写。

所以这本书配了一个工具：`自测.impor`。它本身也是用 Impor 写的，放在本书同一目录下。

```
impor run 自测.impor 6
impor run 自测.impor 全部
```

先交代本书的叫法，后面会一直用：**原生版 5.17** 指现在这版——`impor version` 报 `5.17`，`VERSION` 文件也写 `5.17`，整条链不再需要 CPython；**5.17.2** 指它的前一版，CLI 还是 Python 写的，命令要敲 `python Impor.py run ...`。程序自己只认 `5.17`，这两个名字是书里为了方便才起的。

也正因为换过代，你可能在旧帖子里看到 `python Impor.py`、`ImporPortable.exe`、`impor.pyz` 这些写法——它们全都下架了。看到它们，一律换成 `impor`，参数不变。

不带参数跑一次，它列出二十章的目录。

它会出一道道小题。全二十章，每章五题，一共一百题。你不用写函数，只要把答案填进文件里那张 `作答` 表（20 行 × 5 列，第几行就是第几章），再跑一次，它逐题标出对、错、还是没做；整一百题做完，结尾会把错两题以上的章节点出来，那就是你该回头重读的地方。

第 0 章没有题——它不讲语法，只讲站对地方。除了一百题，另附十三道加练题，专挑 5.17.2 改过口径的地方（字符串能不能遍历、`self` 写不写、`try` 后面能跟几个 `catch`、中文类名、求值顺序、自举判据），用 `加练` 这个参数单独判：`impor run 自测.impor 加练`。

题目不追求偏，追求的是"看着会、写起来错"：`-7 % 3` 等不等于 `-1`，`arrsort` 到底改没改原表，`1 == true` 是真还是假。这些地方本书都实测过，答案以书为准。

答案不会直接给你，但想看可以对答案模式：

```
impor run 自测.impor 答案 6
```

判自己的时候别作弊。真正的信号不是"我看了答案觉得对"，而是"我没看答案也写对了"。

一章五题全对，它会给你盖一枚章，集满 20 枚，结算时有一句话等着你。章不是奖励，是"这一章可以放下了"的收据。

章之外还有十一项成就，打完一章自动判一次，结算最后会列出来：`开卷有益`、`破零`、`盖章人`、`三连`、`五连`、`半程`、`满墙`、`加练通关`、`一字不差`，外加两个隐藏的——一个和"有没有翻过答案"有关，一个要两件事一起做到。想看全貌：`impor run 自测.impor 成就`。

成就不存档，只算这一轮，所以它不会变成负担：你随时可以从零开始，也随时可以从零证明自己。

这本书里还埋了几处小机关，不用刻意找，走到就会遇见：

- 每章开头有一段加底色的「事故速报」。那是别人踩过的现场，先看那段，再看这一章要讲什么，你会读得更专注。
- 每章末尾有一道「三分钟挑战」，答案统一收在附录 G。**六道答案的末尾各藏了一个字**，集齐六个能拼出一句话。
- 附录 E 末尾有一张「诊断台」：遮住右边两列，先猜这条症状属于哪一类错，再对答案。猜错的那些行，正好是你该补的课。
- 附录 K 收着这本书自己印错的三处，原样保留，连报错原文都在。看别人怎么错，比看别人怎么对学得快。
- 附录 L 是成就墙：十一项，两项隐藏。网页版还多一项「彩蛋猎人」。别为了刷成就去刷题，它们是路标，不是任务。
- 二十个彩蛋散在各章末尾，其中五个前面带 ★。看到 ★ 就把那一章记下来。
- 正文最后一关是「终章 BOSS 战」：一段三十行的程序，六个数全错，限时三十分钟。答案在附录 G 最后一节。
- 书配了两套自测：命令行版 `自测.impor`，网页版 `自测.html`（双击就能答题，答案存在浏览器里，判分口径与命令行版一致）。

每章还有一条笨办法，比任何技巧都有效：

1. 照抄一遍示例，跑通，别改。
2. 改一处，猜结果，再跑，看猜得对不对。
3. 合上书，凭记忆默写。写不出来就回去抄第二遍。

三遍下来，语法才真的长在手上。只读一遍，四十八小时后能想起三成。

## 0 序章：第一次碰电脑也不算晚

> **事故速报 · 第 0 章**
> 第一次碰电脑那晚，他把桌面上的图标全拖进了一个叫「新建文件夹」的文件夹，然后找不到浏览器了。
> 三小时后他重装了系统，顺便学会了右键。这件事的教训不是「别乱拖」，是**先搞清楚自己在哪儿**。

**前置**　没有前置　｜　**约**　25 分钟　｜　**学完能**　自己打开命令行、跑出第一条输出，并且看懂一段报错


这一章不写一行 Impor 代码。它只解决一件事：让你敢对着那个黑窗口敲字，并且知道敲错了会怎样。

如果你已经用过命令行，直接跳到第 1 章。

### 0.1 那个黑窗口，不是给黑客用的

按 Windows 键，输入 `cmd`，回车。黑底白字，一个光标在闪。

把它想成一台对讲机：你说一句，它去做，做完回你一句。它不猜你的意思，也不会安慰你。你说"打开那个东西"，它只会问："哪个东西？"

三条规矩，记牢就够用。

1. 一行一句，敲回车才算说完。回车之前随便改，它不会记仇。
2. 命令本身不区分大小写（`dir` 和 `DIR` 一样），文件名和路径要照抄，字母错一个就找不到。
3. 它说的话里，凡是你看不懂的英文，多半都在告诉你哪里不对。别急着关窗口，先读完那一行。

### 0.2 路径就是地址

一个文件住在哪儿，用路径表示：

```
C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0
```

从大到小读：C 盘 → 用户 → 谁 → 桌面 → 文件夹 → 再下一层。`\` 是分隔符，不是斜杠 `/`，这两个在 Windows 里完全不同。

**新手第一个大坑：路径里有空格。** `Impor 5.17.0` 中间有空格，直接用会被命令拆成两半，所以整条路径必须用引号包起来：

```
cd /d "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
```

第二个概念是**当前目录**：窗口此刻"站"在哪个文件夹。你敲的文件名不带路径，它就在当前目录里找。文件明明在，却报"找不到"，九成是你站错了地方——先用 `cd` 看清自己在哪。

### 0.3 四条命令，真的够用

| 想做什么 | 敲什么 |
|---|---|
| 我现在站哪儿 | `cd` |
| 换个地方站 | `cd /d "完整路径"` |
| 看看这里有什么 | `dir` |
| 跑一个 Impor 程序 | `impor run 文件.impor` |

实际走一遍，三行，照抄：

```
cd /d "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
dir *.impor
impor run 你好.impor
```

`/d` 是小脾气：从 C 盘切到 D 盘，不带它窗口会"假装换了，其实没换"。带上它，跨盘也照走。

三个按键能救命：

- `↑` 翻出上一条命令。改几个字再回车，比重新敲快十倍。
- `Tab` 补全文件名，少打错字。
- `Ctrl+C` 打断。程序卡住、在死循环里转，按它。

### 0.4 报错先看三样东西

第一次看到红字别慌。看这三样：

1. **行号**：第几行出的问题。
2. **脱字符 `^`**：它指到的那一小段，就是出错的位置。
3. **"为什么"和"修复"两行**：人话解释和怎么改。

一条真报错，长这样：

```
impor: 语法错误: 第10行 列10: 无法解析的记号 ')' [E2002]  · n4.impor
   9 │         print("进门")
  10 │         raise 坏了()
     │          ^^^^^^^^
  11 │ catch e
  为什么： 这个记号不允许出现在语句的这个位置，解析器无法把它接进当前语法结构。
  修复： 检查前一行是否已经写完整（是否漏了逗号、括号或运算符），必要时先把这一行注释掉再定位。
```

`^^^^` 指着 `raise 坏了`——问题出在这半句，不在下一行。`[E2002]` 是错误编号，记不住不要紧，`impor explain E2002` 能查。

### 0.5 三个零失败练习

**练习一：让它说一句话。**

在这个目录里新建一个文本文件，文件名写 `你好.impor`。记事本保存时把"保存类型"改成"所有文件"，否则它会偷偷存成 `你好.impor.txt`。内容只有一行：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，Impor"</span>)</code></pre>

然后：

```
impor run 你好.impor
```

```
你好，Impor
```

`print` 是"让它说话"，括号里是要说的话。引号的意思是"这是原话，别当命令处理"——这一条后面会反复用到：`print` 里有没有引号，结果完全不同。

**练习二：说三行。**

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第一行"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第二行"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第三行"</span>)</code></pre>

程序从第一行往下执行，输出的顺序就是写下的顺序。这是你对"程序"的第一条直觉：**它按顺序办事，不会跳。**

**练习三：故意写错。**

把 `print` 敲成 `prnt`，再跑一次，把报错读完，然后改回来。

这个练习的重点不是写对，是练"读红字"。会读报错的人，学任何语言都快三倍。

### 0.6 没看懂怎么办

这本书允许你跳着读。卡住的时候，有三条退路：

1. **先跑，后懂。** 把示例原样抄下来跑通，再回头看文字。很多句子要等你手上跑过一次才会亮。
2. **查附录 I。** 一个词一句话，不算术语表，算翻译表。
3. **把报错原文整段贴出来问。** 别只说"报错了"，把窗口里那几行完整贴出，省一半时间。

还有一句要提前说：卡住不是你的问题，是顺序的问题。有的人先懂再写，有的人先写再懂，这本书两头都留了路。


> **三分钟挑战 · 第 0 章**
> 打开终端，敲 `impor version`，把它吐出来的两行抄在书页空白处（第一行是语言版本，第二行是编译器版本）。
> 答案和为什么在附录 G。

## 第一部分 起步

这一部分只有三章，目标很朴素：让你从"打开文件夹不知道点哪个"变成"能写、能跑、能看懂红字"。

很多人卡在第一步不是因为笨，是因为这个项目有四个入口、七种跑法、几十份文档，而它们彼此还有版本差。所以第一章不讲语法，先讲怎么启动、怎么读报错。语法晚半小时学不会有事，环境搞错了会浪费一整天。

## 1 认识 Impor

> **事故速报 · 第 1 章**
> 同一份 `hello.impor`，他电脑上打印 `5`，同学电脑上是 `5.0`。
> 两个人对着截图争了四十分钟，最后发现：两台机器的「版本」其实不是同一个。

**前置**　第 0 章　｜　**约**　45 分钟　｜　**学完能**　跑通三个入口，说清退出码 0 / 1 / 2 / 3 各是谁的锅


### 事件：三个人，三种错，一个入口

开学第一周，老周让我们把上周的作业跑一遍。同一个文件，三个人三种结果。

阿哲双击了桌面上一个叫 `Impor.py` 的文件，黑窗口闪一下就没影了——那是 CPython 时代的入口，系统没给 `.py` 绑解释器。小满照着三年前的帖子敲 `impor run 你好.impor`，得到的是一句「系统找不到指定的文件」。我只敲了 `impor run 你好.impor`，通了。

阿哲不服气："凭什么我的不行？"

老周没急着讲，先问了一句："你俩觉得这是语法错了吗？"

小满说："报错里有 E1015，可能是。"

"不是。"老周把那个脚本打开给我们看——里面只有一行 `use std.mathx`，"语法一个字都没错。错的是它找不到 std 在哪儿。你们用的是便携版，便携版不带标准库目录。"

我补了一句："那阿哲的呢？"

"他双击的是 .py 文件，系统没绑定，窗口一开一关。"老周说，"入口背后是同一份运行时，只是喂进去的方式不一样。选错了，报的错跟代码一点关系都没有。"

小满还不服："那想开图形界面呢？总不能每次都去桌面找图标。"

老周把手放回键盘："Win+R，敲 cmd，回车，敲 `impor-ide`。"

三个字母，编辑器就开了。那一刻我们都有点傻——最好用的那个入口，谁都没写在笔记本上，因为它不需要记住什么目录，也不需要你在哪个文件夹里。

那天最扎人的一句话是他后面说的：**先看版本，再看入口，最后才看代码。**

因为我们发现，桌面上那个文件夹写着 `5.6.0`，程序自己说是 `5.14.0`——差了两个大版本，看着像装错了。阿哲沉默了两秒："所以我昨天重装的那两遍……"（这个文件夹后来被我改名为 `Impor 5.14.0`，两个数字总算对上了。但当时那一下，比任何一句话都更让人记住这条规矩。）

"白装了。"老周说。

这一章就是把这件事排个先后：哪个入口最稳，报错怎么读，退出码什么意思。语法晚半小时学不会有事，环境搞错了会浪费一整天。

### 1.1 它是什么

一句话：Impor（写法上也叫 I++）是一门动态类型的脚本语言，源文件后缀 `.impor`，默认 UTF-8。

它的语法骨架接近 Python，但加了三样 Python 没有的东西：花括号块、管道运算符、以及与 C ABI 打通的编译链。这三样后面都会讲，现在只需要知道它们存在。

几个硬指标，一开始就知道能省很多困惑：

| 项目 | 数量 | 说明 |
|---|---|---|
| 硬关键字 | 55 个 | 语法层锁定，不能当变量名 |
| 内建函数 | 145 个 | 不用导入就能直接调用 |
| 标准库模块 | 49 个 | 用 use 或 import 引入，便携版已随包内置 |
| 执行后端 | 6 种 | 解释、Python 转译、C 编译、纯机器码、字节码、WASM |
| 错误码 | 30 个 | 每个都有文档页和 impor explain 解释 |
| 退出码 | 4 个 | 0 成功、1 运行错、2 语法错、3 用法错 |

有个版本细节必须先戳破，否则你会以为装错了：你桌面上那个文件夹叫 `Impor 5.17.0`，而 `impor version` 报的是 `5.17`。这不是装错，也不是有两份——目录名是打包时随手起的，`VERSION` 文件才是程序自己说的；它叫过 `5.6.0`、`5.14.0`，一直没跟上过。所以规矩只有一条：判断版本的唯一办法是运行 `impor version`，不是看文件夹名。文件夹名是人起的，版本号是程序自己说的。

这不是小事。新手最常犯的错之一，就是照着旧文档的写法去用新版本，然后怀疑自己智商。版本号对不上时，先信命令行，再信文件夹。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：版本.impor</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"这一行能跑，说明环境是通的"</span>)</code></pre>

在 `Impor 5.17.0` 目录下执行（旧版本文档里它可能写作 `Impor 5.6.0` 或 `Impor 5.14.0`，是同一个地方）：

```
impor run 版本.impor
```

输出：

```
这一行能跑，说明环境是通的
```

看到这行字，你已经越过了这个项目 80% 新手的第一道坎。

### 1.2 入口只剩一条主路（另有两扇坏门）

同一套运行时给了你几种启动方式，背后是同一份代码，区别只在"你怎么把命令敲进去"。

| 入口 | 怎么用 | 适合谁 |
|---|---|---|
| `impor` | `impor run 文件.impor` | 原生版起唯一主入口，教程默认用它 |
| `impor.bat` | `impor.bat run 文件.impor` | PATH 没生效时的替补，参数原样转给 `impor_native.exe` |
| `impor editor` | `impor editor 文件.impor` | 想留在终端里改代码 |
| `impor-ide` | Win+R → 输入 `cmd` → 回车 → 敲 `impor-ide` | 想开图形编辑器 |
| `imporc` | `imporc 文件.impor` | 改自举编译器内核的人 |
| `Impor.py`、`ImporPortable.exe`、`impor.pyz` | 已下架 | 原生版砍掉 CPython 后一起没了，只在第 19 章留作历史 |

`impor-ide` 现在能用，但它的坏法值得记一笔，因为你会碰到一模一样的情况：它的转发脚本 `impor-ide.cmd` 只有一行 `start "" "%~dp0impor-ide.lnk"`，快捷方式指向 `C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor编辑器.exe`。前一阵那个目录里**没有**这个 exe（`Test-Path` 返回 `False`）——编辑器被留在了改名前的 `ImporWorkAI` 目录里。所以敲 `impor-ide` 什么都不发生，既不报错也不开窗口。把 exe 复制回去，门就通了。

这就是 Windows 上最常见的一种"程序坏了"：文件搬了，快捷方式没搬。它不给你任何错误提示，只是安静地什么都不做。遇到这种"静默失败"，第一件事是 `Test-Path` 那个目标路径，而不是重装。

原因是安装时在 `%LOCALAPPDATA%\Programs\Impor\bin` 里放了三个转发脚本：`impor.cmd`、`imporc.cmd`、`impor-ide.cmd`，这个目录被加进了 PATH。其中 `impor-ide.cmd` 只有一行，`impor.cmd` 稍长——它要先在 `IMPOR_PKG`、`pkg.txt`、桌面之间找到真正的运行时，再找到 `impor_native.exe` 把参数递过去。`impor-ide.cmd` 自己什么都不干，只是 `start` 一下旁边的 `impor-ide.lnk`，而那个快捷方式指向真正的 `Impor编辑器.exe`。

这里埋着三个坑，都是本机实测踩出来的。第三个坑最阴，先说结论：**`impor.cmd` 曾经有一张子命令白名单。**

白名单里只有 `build run version help doctor check new fmt teach bench lint repl pkg` 这几个，名单外的子命令一律被转给旧的 Python 链路（`ImporPortable.exe`）。于是 `impor ir`、`impor compile --c`、`impor test`、`impor doc`、`impor ast`、`impor tokens` 全都像"没实现"：要么回一句 `unknown command`，要么打一行 `Impor (I++) command line.` 然后退出码 0。真正的原因不是命令没写，而是**这些命令根本没走到原生 CLI 那一步**。白名单已经删掉，现在所有子命令都直连 `impor_native.exe`。

这个坑的教训比坑本身值钱：**当同一句命令直连 exe 能跑、经包装器就不能跑时，问题一定在包装器，不在命令。** 排查顺序永远是——先用 `路径\impor_native.exe 子命令` 直接试，能跑就去看 `.cmd` 怎么转发的。

**第一个坑：`runtime` 是一个目录联接，不是文件夹。**

`Programs\Impor\runtime` 并没有真的存一份运行时，它是指向真实版本目录的联接（junction）。所以你把版本目录改个名字、挪个位置，联接就悬空了，敲 `impor` 只会得到一句冷冰冰的"系统找不到指定的路径"，而不告诉你为什么。

我们改目录名的当天就是这样：目录从 `Impor 5.6.0` 改成 `Impor 5.14.0`，`impor` 立刻全灭。修法是重新连一次，一条命令：

```
mklink /J "%LOCALAPPDATA%\Programs\Impor\runtime" "C:\路径\到\你的\版本目录"
```

**第二个坑：`impor version` 说的版本，由联接指向的那个 exe 决定。**

联接指对了目录，不代表版本就对。本机出现过更隐蔽的情况：`runtime` 指向 5.16.0 的目录，可那个目录里留着的可执行文件还是 5.8.0 的旧货，于是 `impor version` 报 5.8.0，而 `runtime\VERSION` 写着 5.16.0，同一台机器两个答案。

所以别信目录名，也别信 `VERSION` 文件，看 `impor version` 和 `runtime\VERSION` 是不是同一个数。

**还有一条别踩：不要直接敲 `imporc`。**

它启动时会去当前目录读一个 `imporc_args.txt`，那是编辑器替你写好的参数文件；你在随便一个目录里敲 `imporc`，只会得到 `E1099 fileread: 无法打开文件`。要编译就用 `impor build 文件.impor`，别去碰那个内部程序。

最后说一个已经修掉的坑，因为旧资料里还在传：以前 `impor` 命令指向便携版运行时，而便携版没把 `impor/std` 打进包里，跑 `use std.mathx` 会报 `E1015 模块未找到`。5.17.0 修了——打包清单补上了 `impor/std`，现在 `impor run` 跑 `use std.mathx` 得 6（`gcd(12, 18)`），正常。

留一条判据给你：`impor run` 报 `E1015`，先跑 `impor doctor` 看自检里标准库那几项。自检过了还报 `E1015`，就是代码里的导入写错了（模块名拼错、路径不对），不是环境问题。以前还能"换个入口试试"，现在没有第二个入口可换，这条判据反而更好用了。

想在终端里改代码，`impor editor 文件.impor`；想要图形界面，`impor-ide`（但注意上表那条悬空提示）。书里统一用命令行，因为报错信息和退出码只有命令行才完整。

### 1.3 第一个程序：把每一步拆开

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：hello.impor</span>
<span style="color:#8a949e;font-style:italic">// 双斜杠是注释，从 // 到行尾都不执行</span>

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，Impor"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"1 + 2 等于"</span>, <span style="color:#b25000">1</span> + <span style="color:#b25000">2</span>)</code></pre>

```
你好，Impor
1 + 2 等于 3
```

三件事同时发生了。

第一，`print` 是内建函数，不用导入。第二，括号里用逗号分隔的多个值会依次打印，中间自动插一个空格，末尾自动换行。第三，`1 + 2` 是先算出结果 `3` 再打印，不是把算式当字符串打出来。

想打印算式本身，就加引号。引号的意思是"别算，原样输出"。这一条太简单，简单到所有人都以为自己懂了，然后在新手期反复犯错：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#b25000">1</span> + <span style="color:#b25000">2</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"1 + 2"</span>)</code></pre>

```
3
1 + 2
```

注释有两种写法，`//` 和 `#` 都行，也能写在行尾。但给函数写文档注释要用两个井号 `##`，因为 `impor doc` 只认这一种，`//` 写的注释不会被抽进 API 文档。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">## 把两个数相加并返回</span>
<span style="color:#8a949e;font-style:italic">## 参数 a、b 都是数字</span>
<span style="color:#9b2393;font-weight:600">def</span> 相加(a, b)
    <span style="color:#9b2393;font-weight:600">return</span> a + b

<span style="color:#8a949e;font-style:italic">// 这是普通注释，impor doc 不会收录</span></code></pre>

### 1.4 命令行的全部动作

命令行是整个工具链的总开关。下面这张表是 `impor --help` 的整理。不用背，但要知道"遇到这件事该敲哪一条"。

| 命令 | 作用 | 什么时候用 |
|---|---|---|
| `run 文件` | 运行脚本 | 日常 |
| `repl` | 交互式解释器 | 试一句语法 |
| `check 文件` | 只做语法检查 | 保存前 |
| `lint 文件` | 静态检查未定义变量等 | 提交前 |
| `fmt 文件` | 自动排版 | 代码乱了 |
| `fmt 文件 --check` | 只检查、不改文件（回 1 表示需要整理） | CI |
| `test 目录` | 运行测试文件 | 改完代码 |
| `doc 文件` | 生成 API 文档 | 交付模块 |
| `impor editor 文件` | 终端里改代码；调试走 DAP（编辑器侧接管） | 找不到 bug |
| `build 文件` | 编译成原生 exe | 发布 |
| `compile 文件` | 转译成 Python | 想读生成的代码 |
| `ir 文件` | 打印三地址中间表示 | 学编译器 |
| `syntax 关键字` | 查语法，给出意思、格式、例子 | 忘了怎么写 |
| `explain E1001` | 解释错误码 | 看不懂报错 |
| `check-imports 文件` | 逐条核对 `import` 指的路径在不在 | 导入失败 |
| `version` | 版本信息 | 排查环境 |

`check` 和 `run` 的区别值得强调：`check` 只解析、不执行，所以它能在你的代码跑到一半炸掉之前，就告诉你括号少了一个。养成"改完先 check，再 run"的习惯，能省掉大量看不懂的运行时错误。

### 1.5 读懂报错：四段式

Impor 的报错是这个项目做得最扎实的部分之一，它是固定四段：定位、错误码、为什么、修复。以一条默认参数的报错为例：

```
impor: 语法错误: 第4行 列12: 默认参数尚未实现（v3.x 计划） [E2007]
  3 │ print("ok")
  4 │ def f(a, b = 2)
    │            ^^^^
  5 │     return a + b
  为什么： 这个保留字/语法还没有在当前发布线实现。
  修复： 删除该写法，改用已实现的等价写法。
  文档： docs/errors.md#E2007
```

读它的顺序是有讲究的：先看错误码（`E2007` 告诉你这是"未实现的语法"，不是你写错了），再看 `^^^^` 指的那一列（精确到字符），最后看"为什么"和"修复"。还看不懂就把错误码丢给 `impor explain`：

```
impor explain E2007
```

退出码是脚本自动化的接口，含义固定：

| 退出码 | 含义 | 谁的锅 |
|---|---|---|
| 0 | 成功 | 无 |
| 1 | 运行错误（跑起来了，中途炸了） | 逻辑或数据 |
| 2 | 语法错误或文件不存在 | 写法 |
| 3 | 命令行用法错误 | 命令敲错 |

举一个真实场景。写批处理脚本时，`impor run 校验.impor` 返回 2，说明脚本本身没通过语法检查，那么问题一定在脚本里，不在输入数据里。这一个判断就能帮你把排查范围砍掉一半。

会读报错的人和不会读的人，差距不在聪明程度，在"看到红字的第一反应是慌还是找错误码"。

### 1.6 停下来，聊两句

**作者独白：** 我第一次装这门语言，装了三遍。不是装失败，是每次打开看到文件夹写着 `5.6.0`、程序说 `5.14.0`，就以为下错了版本，删了重来。第三遍才想到跑 `version` 看一眼——它一直是对的，是我在跟一个过期的文件夹名较劲。后来我干脆把文件夹改名成 `5.14.0`，这件事从根上消失了；但那一刻学到的做法留了下来：先问程序，别问文件夹。

**问：** 一定要用命令行吗？图形界面不是更简单？

**答：** 平时随便，但交付那天必须会。图形界面能跑代码，不能编译 exe，也不能告诉你退出码。而且你迟早要写自动化脚本，那里没有按钮可按。

**问：** 报错那么长，我该看哪一行？

**答：** 先看方括号里的错误码，再看 `^^^^` 指的位置。剩下的"为什么"和"修复"是给看不懂错误码的人准备的。养成先看码的习惯，速度会快很多。

### 1.7 过关标准

先跑 `impor run 自测.impor 1`，五题全绿，再回来看下面四条。判卷过不了，说明还没过。

能不看笔记完成下面五件事，这一章就算过：

1. 用 `impor run` 跑通一个只有 `print` 的脚本，并说出退出码 0 和 2 分别对应什么。
2. 看到 `[E1015]` 时能立刻想到"模块路径问题"，而不是"语法问题"。
3. 解释 `print(1 + 2)` 和 `print("1 + 2")` 输出不同的原因。
4. 说出 `check` 与 `run` 的区别，并解释为什么先 check 更省时间。
5. 不碰桌面图标，用 Win+R → `cmd` → `impor-ide` 把编辑器开出来一次，并说出它为什么不受当前目录影响。


> **三分钟挑战 · 第 1 章**
> `run 脚本.impor --big` 和 `run --big 脚本.impor`，哪个真的生效？先猜，再跑。
> 答案和为什么在附录 G。


> **彩蛋 · 第 1 章**
> 附录 O 里有一条记录只有 1 个字符：`?`。它能让整份程序在解析阶段就死掉。

这章做完了？去网页版判「第 1 章」那五道题——同一批题，判完盖章。

## 2 值与变量

> **事故速报 · 第 2 章**
> 他写 `if 1 == true`，分支进去了。
> 他盯着屏幕看了十分钟，又开始怀疑键盘，最后怀疑的是自己的常识。

**前置**　第 1 章　｜　**约**　40 分钟　｜　**学完能**　用 `type_of` 认出每一个值的类型，知道整数只有 int64 一档


### 事件：一张被退回的信息卡

小满要给班级做一张信息卡，打印出来贴在公告栏上。阿哲自告奋勇写代码。

他敲的第一行是 `"小明".upper()`。红字出来的时候，他盯了五秒，结论是："中文符号。"

改完还是红。又改，还是红。他最后把整行删了，在旁边写注释：`// 这语言没有大写`。

小满拿过来看了一眼，说："你试试 `upper("小明")`。"

通了。

阿哲的反应很典型："为什么不写在文档里？"小满说："文档里写了字符串不是对象。是你默认它跟 Python 一样。"

第二件事更隐蔽。他们要把卡片上的信息交给另一个程序读，阿哲直接 `print` 了字典，屏幕上出现 `{'姓名': '小明', '班级': '七三'}`。他把这段复制进文件，第二天被退回来，理由是"这不是合法 JSON"。

他当场就急了："我打印出来就是这样啊！"

老周过来只改了一处：`json_encode`。输出变成 `{"姓名":"小明","班级":"七三"}`，双引号，键值都包着，一个空格都不多。

"给人看的和给机器看的，是两种格式。"老周说，"你以为它们在说同一件事，其实一个在说，另一个在喂。"

那一晚阿哲在群里发了一句话，我记到现在：**"语言不欠我一个直觉。"**

这一章讲的就是这些直觉：六种值、`var` 和 `const`、引号与插值，以及那些"看起来该这样、其实不是"的地方。

### 2.1 六种基本值

Impor 的值类型不多。把这六种当成六个抽屉，后面所有困惑都能回到这张表。

| 类型 | 写法示例 | `type_of` 返回 | 说明 |
|---|---|---|---|
| 整数 | `42`、`-7` | `int` | 64 位有符号，不是任意精度 |
| 浮点 | `3.14`、`1.0` | `float` | 双精度 |
| 字符串 | `"你好"`、`'abc'` | `str` | UTF-8，可插值 |
| 布尔 | `true`、`false` | `bool` | 打印成 `True`/`False` |
| 列表 | `[1, 2, 3]` | `list` | 有序、可重复、可混类型 |
| 字典 | `{"键": 1}` | `dict` | 键值对，键必须是字符串 |
| 空值 | `none` | `NoneType` | 表示"没有值" |

实测确认几个容易记错的地方：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">type_of</span>(<span style="color:#b25000">1</span>), <span style="color:#0b7285">type_of</span>(<span style="color:#b25000">1.5</span>), <span style="color:#0b7285">type_of</span>(<span style="color:#0a7d3f">"a"</span>), <span style="color:#0b7285">type_of</span>(<span style="color:#9b2393;font-weight:600">true</span>), <span style="color:#0b7285">type_of</span>([<span style="color:#b25000">1</span>]), <span style="color:#0b7285">type_of</span>({<span style="color:#0a7d3f">"a"</span>: <span style="color:#b25000">1</span>}))</code></pre>

```
int float str bool list dict
```

`none` 打印出来是大写的 `None`，布尔值打印成 `True`/`False`，这是 Python 留下的显示习惯。写代码用 `true`/`false`/`none`，看输出看到 `True`/`False`/`None`，别以为打错了。

### 2.2 var、set、const

**打个比方：变量是贴了标签的盒子。** 标签写 `年龄`，盒子里放 `14`。`set 年龄 = 15` 是换掉盒子里的东西，盒子还是那个盒子——所以后面所有用到 `年龄` 的地方都跟着变了。`const` 是给盒子上封条：装上之后就换不了。

这个比方到哪儿会不准：盒子只能装一个东西，但 Impor 的变量可以先后装不同类型的值（今天是数字，明天是字符串）。它管的是「这个名字指向哪个值」，不是「这个名字必须装什么」。


变量必须先声明再使用。Impor 没有"隐式全局"这种东西：写错一个字母不会悄悄生成一个新变量，而是直接报 `E1008 变量未定义`。

这是好事。拼写错误在第一次运行就暴露，而不是在深夜对数据时才发现"这个数怎么一直是 0"。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">90</span>
<span style="color:#0b7285">print</span>(分数)

分数 = <span style="color:#b25000">95</span>
<span style="color:#0b7285">print</span>(分数)

<span style="color:#9b2393;font-weight:600">set</span> 分数 = <span style="color:#b25000">100</span>
<span style="color:#0b7285">print</span>(分数)</code></pre>

```
90
95
100
```

`var` 是声明，`set` 是"往已有的位置写"。普通变量上 `set x = 值` 和 `x = 值` 等价，`set` 的价值体现在三个地方：给对象属性赋值、给列表下标赋值、在闭包里修改外层变量。养成"声明用 var、改写用 set"的习惯，读代码的人一眼能分出哪行是新建、哪行是覆盖。

常量用 `const`，声明后不可再赋值：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">const</span> 最大人数 = <span style="color:#b25000">50</span>
<span style="color:#0b7285">print</span>(最大人数)</code></pre>

`const` 适合放配置值和魔法数字的具名替代。给 `const` 再赋值会报错，这正好用来防住"某个常量在几千行代码的某处被偷偷改掉"这种事。

顺便记住几个不能当标识符的名字：55 个硬关键字（`if`、`var`、`def`、`class`、`match`……）都不能用；`this`、`static`、`readonly` 是软关键字，语法位置上有特殊含义，其他地方当变量名勉强能过，但强烈不建议；`have` 和 `defer` 字典里挂着名字，实测没语法，别用。标识符可以用中文，`var 总分 = 0` 完全合法，写业务逻辑时中文名反而比拼音缩写更好读。

### 2.3 类型标注只是给人看的

`var x: int = 3` 和 `def 加(a: int, b: int) -> int` 都合法，但 Impor 是动态类型语言，这些标注不参与运行，写错了不会报错。

那它们有什么用？三个：让读代码的人知道意图、让编辑器的悬停提示有内容、让 `impor doc` 生成带类型的签名。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 年龄: <span style="color:#0b7285">int</span> = <span style="color:#b25000">14</span>
<span style="color:#9b2393;font-weight:600">var</span> 名字: <span style="color:#0b7285">str</span> = <span style="color:#0a7d3f">"小明"</span>

<span style="color:#9b2393;font-weight:600">def</span> 平均分(总分: float, 人数: <span style="color:#0b7285">int</span>) -&gt; float
    <span style="color:#9b2393;font-weight:600">return</span> 总分 / 人数

<span style="color:#0b7285">print</span>(平均分(<span style="color:#b25000">270</span>, <span style="color:#b25000">3</span>))
<span style="color:#0b7285">print</span>(名字, 年龄)</code></pre>

```
90.0
小明 14
```

标注可以完全不写，代码照样跑。判断标准很简单：这个值会被别的文件用到，就写标注；只在函数内部活几行的临时变量，别写，写了是噪音。

### 2.4 字符串：引号、转义、插值

单引号和双引号完全等价，选一种用到底即可。字符串里要放引号本身，用反斜杠转义。常用的就这几个：

| 写法 | 含义 |
|---|---|
| `\n` | 换行 |
| `\t` | 制表符 |
| `\"` `\'` | 引号本身 |
| `\\` | 反斜杠本身 |
| `\{` `\}` | 字面花括号 |

真正的重点是插值：一对花括号就能在字符串里算表达式的值。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 名字 = <span style="color:#0a7d3f">"小明"</span>
<span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">92</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，{名字}，你的分数是 {分数} 分"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"总分是 {分数 * 3} 分"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"花括号要这样写：\{名字\}"</span>)</code></pre>

```
你好，小明，你的分数是 92 分
总分是 276 分
花括号要这样写：{名字}
```

注意插值是"表达式"，不是"变量替换"：花括号里可以写算术、函数调用、下标访问，都会被求值。想让花括号原样出现就必须转义。这个坑在生成 JSON 或模板文本时几乎必然踩一次，而且踩的时候通常正在赶时间。

**这里曾经有个缺口，值得写下来，因为它解释了"为什么书里的老版本会教你绕路"。**

5.17 的原生后端上，插值里的名字如果写成中文，`{名字}` 会被**原样输出**，不参与求值；换成 ASCII 名字就正常：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">5</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"n={n + 1}"</span>)</code></pre>

```
n=6
```

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 名字 = <span style="color:#0a7d3f">"小明"</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，{名字}"</span>)</code></pre>

现在的输出是 `你好，小明`。但在 5.17 上它输出的是 `你好，{名字}`——原因是插值改写那一层判断"花括号里是不是一个完整表达式"时，只把 ASCII 字母数字下划线当词字符，中文首字节被判成"普通文本"。**这是编译器侧的缺口，不是语言设计**，规格里插值对所有引号字符串生效。

这个缺口现在已经补上了：判断词字符时加一条"字节值 ≥ 128 也算"，两行代码。补上之后中文名、混着写都正常，`"n={n} 中文{名字}"` 也会老老实实输出 `n=5 中文小明`。所以第 2.4 节这一页你现在可以放心照抄，见到的每段输出都是实跑结果。

在补上之前，中文变量想插值只有两条稳的路：一是插值里只用 ASCII 名字，二是先拼再用 `print` 的逗号分隔。第二条路现在依然是常用手法，主要因为它顺手——顺手到很多人修好之后还是这么写：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 名字 = <span style="color:#0a7d3f">"小明"</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，"</span>, 名字)</code></pre>

```
你好， 小明
```

注意第二条会在逗号那里多出一个空格——`print` 的参数之间自动加空格。要精确控制间距就自己拼：`print("你好，" + 名字)`。

多行文本用三引号，里面的换行会保留：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 信 = <span style="color:#0a7d3f">"""第一行
第二行
第三行"""</span>
<span style="color:#0b7285">print</span>(信)</code></pre>

字符串拼接用 `+`，重复用 `*`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"ab"</span> + <span style="color:#0a7d3f">"cd"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"ab"</span> * <span style="color:#b25000">3</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"-"</span> * <span style="color:#b25000">20</span>)</code></pre>

```
abcd
ababab
--------------------
```

`"-" * 20` 在做终端表格的分隔线时非常顺手，记住它，后面实战会反复用到。

一条旧笔记顺便更正：5.14 时代 `字符串 * 整数` 会附带一条 `算术 '*' 两侧类型不匹配` 的类型警告，结果正确但吵。原生版起这条警告没了，`"-" * 20` 干净输出。你在旧版本上看到它，忽略即可。

**一个已经被修掉的分叉：字符串用 `for` 遍历，曾经两条路给的答案不一样。**

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#0a7d3f">"abc"</span>
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(s))
<span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> c <span style="color:#9b2393;font-weight:600">in</span> s
    n = n + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(n)</code></pre>

```
3
3
```

`len` 说三个字符，循环也确实转了三轮。

这里要留一段记录，因为它是全书最安静的一类事故。5.17 之前，这段代码在原生快速路径上第二行给 `0`——不是"少读了一个字符"，而是整段循环被跳过，程序照常跑完、照常打印一个看起来合理的数字，**不报错、不警告、退出码都是 0**。作者本人就是写字符累加时撞上的，先怀疑公式，再怀疑 `ord`，最后才发现循环根本没有开始。

5.17 把两条路对齐了，现在原生路径和解释器都遍历三次，`impor run` 与 `IMPOR_RUN_NATIVE=0` 输出一致。记录留着的原因不是怀旧：**同一个脚本换后端结果就变**这件事在 5.17 的演进里反复出现，凡是"数字看着合理但总数不对"的故障，先怀疑"这段是不是根本没执行"。

正确写法有两种，都在下标上做文章：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#0a7d3f">"abc"</span>
<span style="color:#9b2393;font-weight:600">var</span> t = <span style="color:#0a7d3f">""</span>
<span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">while</span> i &lt; <span style="color:#0b7285">len</span>(s)
    t = t + <span style="color:#0a7d3f">"["</span> + s[i] + <span style="color:#0a7d3f">"]"</span>
    i = i + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(t)
<span style="color:#0b7285">print</span>(s[<span style="color:#b25000">1</span>:<span style="color:#b25000">3</span>])</code></pre>

```
[a][b][c]
bc
```

顺带把两条相邻的边界一起记住：`strsplit(s, "")` 想按字符拆开会报 `E1005 empty separator`，这条路走不通；切片 `s[1:3]` 是支持的，取到 `bc`，左闭右开，和列表一致。

### 2.5 整数是 64 位的（全域一种口径）

这是全书最容易让人怀疑自己的一个点。旧版它真会给两个互相矛盾的答案；原生版之后答案统一了，但坑没有消失，只是换了一种坑法——从"两处不一致"变成了"两处都不宽容"。

同一句代码，在命令行里跑会报错，在图形编辑器里跑却一切正常：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 极限 = <span style="color:#b25000">9223372036854775807</span>
<span style="color:#0b7285">print</span>(极限 + <span style="color:#b25000">1</span>)</code></pre>

命令行 `impor run 大数.impor` 的输出：

```
运行错误: 第2行: OverflowError: 整数溢出：超出 64 位有符号整数范围（加法） [E1012]
```

这一段在 5.17.2 时代是有对照的：那时在 `Impor编辑器` 里点"运行"走的是 CPython，整数是宿主 Python 的任意精度，同一句能算出 `9223372036854775808`，于是就有了"一句代码两个结果"这个现象。

原生版之后这个对照没了。原生后端下面没有宿主 Python，整数就是 C 的 `int64`，`impor run`、`impor repl`、编辑器点运行、编出来的 exe，四条路现在是同一个口径——一律 `E1012`。我在这台机器上实测过：在 `impor repl` 里敲 `print(9223372036854775807 + 1)`，一样是 `整数溢出：超出 64 位有符号整数范围（加法） [E1012]`，一个数字都算不出来。

理解这件事的关键一句话没变，只是范围扩大了：**"64 位"是交付层的规矩，而原生之后，交付层就是全部。**

原因很朴素：解释器内部现在就是 C 的 `int64`，没有更大的整型可用。默认按最终产物能接受的语义跑，才不会出现"解释器里好好的、编译出来算错"这种最难查的事故。

于是就有了这张表。这张表比任何口诀都好用，遇到"整数怎么又溢出了"直接查：

| 你在哪儿跑 | 整数语义 | 越界时 |
|---|---|---|
| `impor run 文件` | int64 | 报 `E1012`，退出码 1 |
| `build`、`native`、`vm`、`wasm` | int64（产物只有这一种口径） | 编译期或运行期拒绝 |
| `repl` 交互式解释器 | int64（原生 REPL 也是编译执行） | 报 `E1012`，不中断会话 |
| 图形编辑器点"运行" | int64 | 报 `E1012` |

以前最后两行是特权：编辑器和 REPL 直接调解释器，没走 `run` 那道闸门，所以编辑器里能算通的脚本拿去看 `build` 会死在 `E1012`。原生之后闸门拆了——现在没有“绕过闸门”的路，也就没有这种落差。这不是退步，是**同一份代码在哪儿跑都是同一个答案**。代价也说清楚：想在 Impor 里做任意精度计算（比如 2 的 100 次方），现在做不到，这件事得等大整数或 `decimal` 进标准库。

以前这里还有两条辅助手段，现在都没了。这一版必须交代清楚，否则你会照着敲，然后怀疑是自己装坏了：

- `check-int`（交付前扫字面量）：原生 CLI 根本没有这个子命令，敲了只会得到一句"文件不存在"。
- `--big`（任意精度试跑）：这个开关还会被接受，但**什么都不做**——C 产物本来就按 int64 编译，加了它照样 `E1012`。而且它压根没出现在 `impor help` 的命令列表里，属于幽灵开关。

更糟的是 `E1012` 的报错文本本身还留着旧建议：

```
修复： 缩小数值范围，或把大数拆成多步并检查边界；确实需要任意精度时用 `impor run 脚本.impor --big`（C 产物按 int64 编译，不提供大整数）。
```

一句话里前后自相矛盾——括号里明明写着"不提供大整数"，前面却让你加 `--big`。这条提示是错的，别照抄。

顺带一个同类毛病：同一个报错把行号写成了"第0行"（真错在第 2 行）。原生后端刚接手诊断，行号映射还没对齐，遇到行号离谱就按代码位置自己对一遍。

最后说清取舍，免得你以为这是个缺陷。int64 让解释器、C 后端、机器码后端逐位一致，编出来的 exe 才是"真的快、真的和调试时一样"；代价是丢掉大整数，而且是**彻底**丢掉——以前还能退到 CPython 那边算，现在退不了。所以写算法时的规矩只有一条：凡是可能超过 9.2e18 的中间结果，都别指望语言替你兜，自己拆步、自己检查边界。真需要任意精度，把它写成 Impor 层的库（比如用两个 int64 拼一个 128 位），而不是指望开关。

### 2.6 打印规则

`print` 的行为有三条，记住就不会被输出格式搞糊涂。

第一，多个参数用空格分隔。第二，末尾自动换行。第三，容器打印出来的是带引号的调试格式，字典的字符串键显示为单引号。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"姓名"</span>, <span style="color:#0a7d3f">"分数"</span>, <span style="color:#0a7d3f">"等级"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#b25000">88</span>, <span style="color:#b25000">92.5</span>, <span style="color:#9b2393;font-weight:600">true</span>, <span style="color:#9b2393;font-weight:600">none</span>)
<span style="color:#0b7285">print</span>([<span style="color:#b25000">1</span>, <span style="color:#0a7d3f">"a"</span>, <span style="color:#9b2393;font-weight:600">true</span>])
<span style="color:#0b7285">print</span>({<span style="color:#0a7d3f">"语文"</span>: <span style="color:#b25000">90</span>, <span style="color:#0a7d3f">"数学"</span>: <span style="color:#b25000">95</span>})</code></pre>

```
姓名 分数 等级
88 92.5 True nil
[1, 'a', True]
{'语文': 90, '数学': 95}
```

空值打印出来是 `nil`——书上旧版本写作 `None`，那是解释器沿用了 Python 的叫法；5.17 的原生后端统一打 `nil`，和关键字章节里那个词对齐了。

最后一行值得盯一秒：你输入的是双引号，输出的是单引号。这是"显示格式"，不是"值变了"。

但如果你要把字典原样写进文件、还想让别的程序读得懂，就不要 `print` 它，用 `json_encode`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">json_encode</span>({<span style="color:#0a7d3f">"语文"</span>: <span style="color:#b25000">90</span>, <span style="color:#0a7d3f">"数学"</span>: <span style="color:#b25000">95</span>}))</code></pre>

```
{"语文":90,"数学":95}
```

这才是标准 JSON，键和值都用双引号。同一个字典，两种输出，用途完全不同——一个是给人看的，一个是给机器看的。分不清这两者，是很多"我的 JSON 解析不了"事故的起点。

### 2.7 陷阱清单

这六条全部是实测踩出来的，每条对应一个具体报错。

一、字符串没有方法。`"abc".upper()` 会报解析错误，因为字符串不是对象，没有成员函数。所有字符串操作都是内建函数，写成 `upper("abc")`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">upper</span>(<span style="color:#0a7d3f">"abc"</span>), <span style="color:#0b7285">lower</span>(<span style="color:#0a7d3f">"ABC"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">trim</span>(<span style="color:#0a7d3f">"  hi  "</span>), <span style="color:#0b7285">len</span>(<span style="color:#0a7d3f">"你好"</span>))</code></pre>

```
ABC abc
hi 2
```

二、`args` 是函数不是变量。命令行参数要用 `args()`，写成 `len(args)` 会得到 `TypeError: object of type 'function' has no len()`。

三、`1 == true` 为真。布尔和整数比较时会当作数值，`true` 等于 `1`。所以判断"是不是布尔"不能靠 `== true`，要用 `type(x) == "bool"`。

四、变量必须声明。没有 `var` 的赋值是未定义变量，不是隐式创建。

五、`/` 永远得浮点。`7 / 2` 是 `3.5`，整除要用 `div(7, 2)` 得到 `3`。

六、浮点显示很长。`avg([88, 92, 79])` 打印出 `86.33333333333333`，落盘或展示前先 `round`。

### 2.8 停下来，聊两句

**作者独白：** 写 `"abc".upper()` 那次，我盯着 `E2002` 看了十分钟，反复检查引号是不是中文符号。真正的原因简单到可笑：字符串不是对象，它没有方法。这个念头一旦没有，你怎么检查语法都没用。

**问：** 用中文当变量名，是不是不太专业？

**答：** 在这是合法的，`var 总分 = 0` 能跑。真正的判据是可读性：`总分` 比 `zf` 强，但 `userName` 比 `用户名` 更贴合外部接口的写法。别为了"显得专业"把能读的名字换成缩写。

**问：** 为什么我打印字典，引号变成了单引号？

**答：** 那是给人看的调试格式，不是你写错了。要交给别的程序读，用 `json_encode`。

**问：** 类型标注写错了会报错吗？

**答：** 不会。它是写给人看的注释，不参与运行。别指望它帮你抓错。

### 2.9 过关标准

先跑 `impor run 自测.impor 2`，五题全绿。

1. 说出六种基本值，并各写一行代码打印它们的 `type_of`。
2. 用一行插值打印"你好，X，你的总分是 Y 分"，其中 Y 由三项分数相加算出。
3. 解释同一句越界代码为什么在命令行报 `E1012`、在编辑器里却能算出结果，并说出 `--big` 该写在哪。
4. 不看文档写出"分隔线"的字符串重复表达式。
5. 解释 `print({"a": 1})` 与 `print(json_encode({"a": 1}))` 的输出差异。


> **三分钟挑战 · 第 2 章**
> `"-" * 5` 在 5.14 会附带一条类型警告。到 5.17，它还会吵吗？
> 答案和为什么在附录 G。


> **彩蛋 · 第 2 章**
> 第 2 章开头那个人写 `if 1 == true`，分支真的进去了。别急着笑他，先跑一遍。

这章做完了？去网页版判「第 2 章」那五道题——同一批题，判完盖章。

## 3 运算符与表达式

> **事故速报 · 第 3 章**
> 他用 `/` 算分页，34 条记录 8 条一页，打印出 `4.25` 页。
> 于是他学会了四舍五入，却不知道为什么半页也算一页。

**前置**　第 2 章　｜　**约**　35 分钟　｜　**学完能**　分清 `/`、`div()`、`%`，并且记住 `//` 是注释不是整除


### 事件：运动会的一分之差

运动会结束那天，小满在做小组总分表。扣分项、加分项、平均分，一个下午的数据。

结果出来，七三班比七四班低一分。班长不信，拿计算器一格一格手算，算出我们该高一分。

两边差了整整一分，只在一个地方：扣分算平均。

阿哲写的是 `div(扣分合计, 人数)`。数据里扣分合计是 `-7`，人数是 `2`。他想的是"每人扣 3.5，取 3 分"。程序给的是 `-4`。

"负七除以二，怎么会是负四？"

老周在纸上画了一条数轴，把 `-3.5` 点上去，然后说："向下取整，是往左走。左边是 `-4`。"

阿哲愣了半天："可 Python 里是 -3。"

"那是向零取整。"老周说，"这不是谁对谁错，是你换了语言还带着上一种语言的手感。"

那一分最后没要回来，因为按规则确实是这么算的。但那天之后，我们班交作业前都会干一件事：把负数代进去跑一遍。

这就是这一章的全部内容：运算符的脾气。它们只有十几个，但每一个都有一条会让你在深夜怀疑数据的边角规则。

### 3.1 算术：三个必须记住的规则

按踩坑频率排序。

第一条，`/` 出浮点，`div()` 出整数且向下取整。第二条，`%` 是「向下取余」，和 `div()` 是同一对：`-7 % 3` 得 `2`（C 给你 `-1`），而且 `a == div(a, b) * b + a % b` 永远成立。第三条，没有幂运算符，立方要写 `x * x * x`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#b25000">7</span> / <span style="color:#b25000">2</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">div</span>(<span style="color:#b25000">7</span>, <span style="color:#b25000">2</span>), <span style="color:#0b7285">div</span>(-<span style="color:#b25000">7</span>, <span style="color:#b25000">2</span>))
<span style="color:#0b7285">print</span>(-<span style="color:#b25000">7</span> % <span style="color:#b25000">3</span>, <span style="color:#b25000">7</span> % <span style="color:#b25000">3</span>)
<span style="color:#0b7285">print</span>(<span style="color:#b25000">2</span> + <span style="color:#b25000">3</span> * <span style="color:#b25000">4</span>)
<span style="color:#0b7285">print</span>((<span style="color:#b25000">2</span> + <span style="color:#b25000">3</span>) * <span style="color:#b25000">4</span>)</code></pre>

```
3.5
3 -4
2 1
14
20
```

`div(-7, 2)` 得到 `-4`，是向下取整而不是向零取整。这跟 C 语言相反，跨语言移植算法时要留神：同样的表达式，C 给你 `-3`，Impor 给你 `-4`，然后你的分页计算会差一页。

`%` 同理，也是向下取：`-7 % 3` 是 `2`，不是 `-1`。这一门语言里其实有三套除法，每一套都写明白了：

| 写法 | 规则 | `-7` 与 `3` 的结果 | 和谁像 |
|---|---|---|---|
| `a / b` | 浮点除法，永远出小数 | `-2.333333333` | Python 3 |
| `div(a, b)` | 整除，向下取整 | `-3` | Python 的 `//` |
| `a % b` | 取余，符号跟除数走 | `2` | Python 的 `%` |

三套不是三套马虎，是三种用途：算比例用 `/`，切页、分组用 `div`，循环回绕（`(i + 1) % n`）用 `%`。真正会出事的是把 C 的习惯带过来——C 的 `/` 向零截断、`%` 符号跟被除数，同一个式子给你 `-2` 和 `-1`，两边都对，答案差一页。

还有一个更细的坑：**测取模要先加括号**。`-7 % 3` 里那个负号属于谁，不同解析器有不同答案；要证明「`%` 是向下取余」，写 `(0 - 7) % 3`，别写 `-7 % 3`。当前版本两者都给 `2`，但拿带负号的字面量去测运算符语义，测到的往往是一元负号的优先级，不是取模本身。

### 3.2 比较与逻辑

比较返回布尔：`==`、`!=`、`>`、`<`、`>=`、`<=`。逻辑用 `and`、`or`、`not`，不是 `&&`、`||`（虽然词法层认这两个符号，但语法冻结后不要依赖它们）。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">92</span>
<span style="color:#0b7285">print</span>(分数 &gt;= <span style="color:#b25000">60</span>, 分数 &lt; <span style="color:#b25000">60</span>)
<span style="color:#0b7285">print</span>(分数 &gt;= <span style="color:#b25000">90</span> <span style="color:#9b2393;font-weight:600">and</span> 分数 &lt;= <span style="color:#b25000">100</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">not</span> (分数 &lt; <span style="color:#b25000">60</span>))
<span style="color:#0b7285">print</span>(分数 == <span style="color:#b25000">92</span> <span style="color:#9b2393;font-weight:600">or</span> 分数 == <span style="color:#b25000">93</span>)</code></pre>

```
True False
True
True
True
```

不同字符串比较按字典序，`"a" < "b"` 为真；字符串和数字比较会报类型错误 `E1002`。这是好事：Python 2 时代那种 `1 < "a"` 的诡异结果不会出现。

### 3.3 没有三元表达式：一行 if 就是最短的写法

很多语言有 `条件 ? 真值 : 假值` 这种三元写法，用来替代"只有一行 if"的场景。语法条目表里也留着 `?` 的条目，但**写成语句实测会被解析器拒绝**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">58</span>
<span style="color:#9b2393;font-weight:600">var</span> 评价 = 分数 &gt;= <span style="color:#b25000">60</span> ? <span style="color:#0a7d3f">"及格"</span> : <span style="color:#0a7d3f">"不及格"</span>
<span style="color:#0b7285">print</span>(评价)</code></pre>

```
第 2 行: 无法识别的语句 [ ? ] type= 4  pos= 31
第 2 行: 编译失败，不生成产物
```

正确写法是先给默认值，再用 if 覆盖——两行，但一眼能看懂：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">58</span>
<span style="color:#9b2393;font-weight:600">var</span> 评价 = <span style="color:#0a7d3f">"不及格"</span>
<span style="color:#9b2393;font-weight:600">if</span> 分数 &gt;= <span style="color:#b25000">60</span>:
    评价 = <span style="color:#0a7d3f">"及格"</span>
<span style="color:#0b7285">print</span>(评价)</code></pre>

```
不及格
```

这也是"文档写了、实现没跟上"的一个例子，和下一节的自增一样。遇到这类情况不用纠结，记住结论：**Impor 没有三元表达式，要选值就写 if。**

### 3.4 复合赋值：只用 += 这一族

`+=`、`-=`、`*=`、`/=`、`%=` 都支持。`++` 和 `--` 虽然出现在词法表里，但实测在语句位置会被解析器拒绝（`E2002 无法解析的记号 '++'`），所以自增一律写 `x += 1`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 总 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">5</span>)
    总 += i
<span style="color:#0b7285">print</span>(总)

<span style="color:#9b2393;font-weight:600">var</span> 次数 = <span style="color:#b25000">0</span>
次数 += <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(次数)</code></pre>

```
10
1
```

这是典型的"文档写了、实现没跟上"。遇到这类情况不用纠结，记住结论就行：Impor 的自增只有 `+= 1` 一种写法。

### 3.5 管道运算符：Impor 最值得学的语法

管道 `|>` 把左边的值当成右边函数的第一个参数。`数据 |> 函数` 等于 `函数(数据)`。单看一句没意义，连起来就是数据处理流水线：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 加十(x)
    <span style="color:#9b2393;font-weight:600">return</span> x + <span style="color:#b25000">10</span>

<span style="color:#0b7285">print</span>(<span style="color:#b25000">3</span> |&gt; 加十)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"hello"</span> |&gt; <span style="color:#0b7285">upper</span> |&gt; <span style="color:#0b7285">len</span>)
<span style="color:#0b7285">print</span>([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>] |&gt; <span style="color:#0b7285">len</span>)</code></pre>

```
13
5
3
```

第二行是整个语法的最好例子：`"hello"` 交给 `upper` 变成 `"HELLO"`，再交给 `len` 得到 `5`。

如果不用管道，要写成 `len(upper("hello"))`，括号从里往外读，三层以上就得开始数括号。管道把"从里往外"改成"从左往右"——这正是它存在的唯一理由，也是最容易被低估的理由。写过两百行嵌套调用之后再回到管道，你会觉得以前都在受刑。

管道只能把左边当成第一个参数，所以带多个参数的函数最多预填第一个。想传第二个参数，还是老实写函数调用。

还有一个边界：管道右边必须是"函数值"，不能是算式。`3 |> 加十` 合法，`3 |> 加十 + 1` 不合法，解析器不会替你想。

### 3.6 优先级

从高到低：括号、一元（`not`、`-`）、乘除取余、加减、比较、`and`、`or`、`?:`、管道。

这张表不用背，只需要记住一句话：**不确定就加括号**。Impor 的优先级是为解析方便设计的，不是为你记忆设计的。

`not` 的位置尤其容易错。`not a == b` 是 `not (a == b)` 还是 `(not a) == b`？实测是前者，但没人愿意在代码评审时争论这个，写 `not (a == b)` 就完了。

### 3.7 陷阱

一、`div` 是函数不是运算符，`7 div 2` 不合法。

二、`%` 对负数跟着被除数。环状索引、循环取模这类算法要自己补正：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 环形下标(i, n)
    <span style="color:#9b2393;font-weight:600">var</span> r = i % n
    <span style="color:#9b2393;font-weight:600">if</span> r &lt; <span style="color:#b25000">0</span>
        <span style="color:#9b2393;font-weight:600">return</span> r + n
    <span style="color:#9b2393;font-weight:600">return</span> r
<span style="color:#0b7285">print</span>(环形下标(-<span style="color:#b25000">1</span>, <span style="color:#b25000">5</span>))</code></pre>

```
4
```

三、浮点相等不可靠。`0.1 + 0.2 == 0.3` 是假，要比较就用差值阈值。

四、管道不能跨行随意断。长流水线要么一行写完，要么拆成几个中间变量。可读性比"优雅"重要。

### 3.8 停下来，聊两句

**作者独白：** 我写过一个分页计算，按 Python 的写法写成 `(总数 - 1) // 每页`，换到 Impor 用 `div` 之后页数少了一页。查了半小时，最后发现是负数那一条：`div(-7, 2)` 在这里是 `-4`，不是 `-3`。向下取整这件事，跨语言就是会咬人。

**问：** 优先级表要背吗？

**答：** 不用。只记住"不确定就加括号"，一辈子够用。

**问：** 管道看起来很花哨，真的值得学吗？

**答：** 它唯一的用途是把"从里往外读"改成"从左往右读"。当你开始写三层以上嵌套调用时，它不是花哨，是救命。

**问：** `x += 1` 和 `++` 有区别吗？

**答：** 这门语言里只有前者能跑。`++` 在词法表里躺着，但语句层不认，别试。

### 3.9 过关标准

先跑 `impor run 自测.impor 3`，五题全绿。

1. 说出 `/` 与 `div` 的三处差异（返回值类型、对负数的行为、写法）。
2. 用管道把 `"  Hello  "` 变成 `5`（提示：先 trim 再 len）。
3. 用三元写一行"成绩转等级"，90 分以上为优，其余为良。
4. 解释 `-7 % 3` 为什么是 `-1`，并写出让环状下标永远为正的函数。

### 彩蛋一｜排序之后，它去哪儿了

一段代码，只有三行：

```
var a = [3, 1, 2]
arrsort(a)
print(a)
```

结果是 `[3, 1, 2]`。不报错，不警告，`a` 一丝没动。

问题：那排好的 `[1, 2, 3]` 去哪了？它现在还在内存里吗？如果还在，是谁拿着它？

提示：第 6 章有一张"谁改原表"的表。答案见附录 G。

> **三分钟挑战 · 第 3 章**
> `print(7 / 2)` 和 `print(div(7, 2))` 分别打印什么？再试试 `7 // 2` 会怎样。
> 答案和为什么在附录 G。


> **★ 彩蛋 · 第 3 章**
> `div(-7, 2)` 是 `-4`，不是 `-3`。负数整除往下走，不往零走。

这章做完了？去网页版判「第 3 章」那五道题——同一批题，判完盖章。



## 第二部分 组织代码

第一部分结束时，你已经能让电脑听你的话。这一部分要解决的是另一个问题：让代码听你的话。

差别在哪？能打印一个三角形，靠的是"知道循环怎么写"；能维护一个两百行的记账脚本，靠的是"知道循环该结束在哪、函数该切在哪、数据该装在什么容器里"。

这一部分有一个反复出现的主题：**Impor 里很多函数是"返回新的"，不是"改原来的"。** 这不是设计怪癖，是刻意的选择——不改别人的数据，就不会有"我只是想排个序，结果原表被改了"这种事。代价是你要记住哪些函数会动手、哪些只是递给你一份新的。第 6 章有一张表专门治这个。

## 4 分支与循环

> **事故速报 · 第 4 章**
> 他删了一个缩进。程序没报错。
> 三条语句里只有第一条还属于 `if`，后面两条变成了「每章都执行」——安静得像什么都没发生。

**前置**　第 3 章　｜　**约**　40 分钟　｜　**学完能**　写出 `for`、`while`、`match` 三种控制流，知道 `range` 不含末尾


### 事件：值日表多值了一天

值日表是阿哲主动接的活：六组人，一天一组，循环排下去。

他写的是 `for i in range(1, 6)`。跑完发现只排到第五组，第六组一次都没轮到。他改成 `range(1, 7)`，第六组出现了，可第五组又少了一天。

小满说："你把两端都想成包含的了。"

"那到底包不包含？"

"包含左边，不包含右边。"

阿哲把这句话抄在了本子第一页。后来这本子传遍了半个班。

同一天下午，他还干了一件更惊险的事。为了"一直排到所有人轮完"，他写了个 `while i < 6`，里面忘了写 `i += 1`。

程序没有崩。屏幕上什么都没有，风扇开始响。

三十秒后，编辑器的输出窗口弹出一行：`⏹ 已停止（用户中止）`——其实是它自己掐的。阿哲砸了一下键盘："这破编辑器卡死了！"

老周走过去看了一眼代码，笑了："它救了你一条命。要是没这道闸门，你这台机器今晚就别想关机了。"

这两件事，一个教人"边界在哪"，一个教人"什么时候该停"。它们都在这一章里。

程序和计算器的分界线，是"能不能根据情况做不同的事"。这一章讲的就是这条线。

学完你会发现自己写的第一批"真程序"，几乎都是"遍历一堆东西，挑出符合条件的，累加或打印"。这个骨架能撑很久。

### 4.1 两种块写法，选一种，别混

Impor 同时支持缩进块和花括号块，两种写法语义完全一样，但**同一个文件里不要混用**。这是这个语言在演进中留下的两种"方言"：标准库和引擎源码用花括号，示例和教学材料用缩进。作为学习者，你只需要挑一种。

缩进块（推荐给从 Python 过来的人）：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">85</span>
<span style="color:#9b2393;font-weight:600">if</span> 分数 &gt;= <span style="color:#b25000">60</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"及格"</span>)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"继续加油"</span>)</code></pre>

花括号块（推荐给从 C、JavaScript 过来的人，也推荐给需要大段增删代码的场景）：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">85</span>
<span style="color:#9b2393;font-weight:600">if</span> 分数 &gt;= <span style="color:#b25000">60</span> {
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"及格"</span>)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"继续加油"</span>)
}</code></pre>

为什么"别混"是硬要求：缩进块靠行首缩进判断块边界，花括号块靠括号，两者的解析规则不同。如果在同一段落里一会儿用冒号缩进、一会儿用花括号，解析器会在某个你没预料的位置结束块，报错指向的行往往不是真正错的那一行。实测中最常见的表现是"明明缩进对齐了，却报意外的缩进"。

本书统一用缩进块，只在讲到标准库源码时用花括号。

### 4.2 if / elif / else

条件必须是布尔值，Impor 不做真值判断：`if 1` 会报类型错误，必须写 `if 1 != 0`。这条规则一开始会觉得啰嗦，但它消灭了一整类"空列表、空字符串、零值到底算不算假"的争议。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">85</span>

<span style="color:#9b2393;font-weight:600">if</span> 分数 &gt;= <span style="color:#b25000">90</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"优"</span>)
<span style="color:#9b2393;font-weight:600">elif</span> 分数 &gt;= <span style="color:#b25000">80</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"良"</span>)
<span style="color:#9b2393;font-weight:600">elif</span> 分数 &gt;= <span style="color:#b25000">60</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"及格"</span>)
<span style="color:#9b2393;font-weight:600">else</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"不及格"</span>)</code></pre>

```
良
```

`elif` 是唯一推荐写法。`elseif` 是历史别名，虽然还能解析，但 `impor fmt` 会把它改成 `elif`，写 `elseif` 只会让你在别人眼里显得没读规范。

单行块也支持，适合极短的分支：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 温度 = <span style="color:#b25000">30</span>
<span style="color:#9b2393;font-weight:600">if</span> 温度 &gt; <span style="color:#b25000">28</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"开空调"</span>)</code></pre>

嵌套不要超过三层。到第四层就该提取函数了，不是因为语言限制，是因为人脑记不住。

### 4.3 while

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 余额 = <span style="color:#b25000">100</span>
<span style="color:#9b2393;font-weight:600">while</span> 余额 &gt; <span style="color:#b25000">0</span>
    余额 -= <span style="color:#b25000">30</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"消费 30，剩余"</span>, 余额)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"余额不足，停止"</span>)</code></pre>

```
消费 30，剩余 70
消费 30，剩余 40
消费 30，剩余 10
消费 30，剩余 -20
余额不足，停止
```

注意最后一步余额变成了负数才退出循环。想避免"透支"，条件要写 `余额 >= 30`。这类差一步的边界错误是初学者最高频的 bug，写循环时先问自己一句：退出时那个值合法吗？

`while true` 配 `break` 是另一种常用形态，适合"不知道要循环几次，靠条件退出"的场景：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">while</span> <span style="color:#9b2393;font-weight:600">true</span>
    n *= <span style="color:#b25000">2</span>
    <span style="color:#9b2393;font-weight:600">if</span> n &gt; <span style="color:#b25000">100</span>
        <span style="color:#9b2393;font-weight:600">break</span>
<span style="color:#0b7285">print</span>(n)</code></pre>

```
128
```

### 4.4 for 与 range

**打个比方：循环是传送带。** 传送带每送过来一个东西，你就做一遍同样的动作，做完等下一个。`range(3)` 就是「排三个号」：0、1、2。

这个比方到哪儿会不准：传送带不会自己停，循环会——条件不成立就出圈；条件写错它就一直转，这时候按 `Ctrl+C`。


`for` 只能遍历"可迭代的东西"，不能写 C 风格的三段式。遍历列表拿元素，遍历字典拿键，遍历 `range` 拿数字。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">for</span> 水果 <span style="color:#9b2393;font-weight:600">in</span> [<span style="color:#0a7d3f">"苹果"</span>, <span style="color:#0a7d3f">"香蕉"</span>, <span style="color:#0a7d3f">"橘子"</span>]
    <span style="color:#0b7285">print</span>(水果)

<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">3</span>)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第"</span>, i, <span style="color:#0a7d3f">"次"</span>)

<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#b25000">10</span>, <span style="color:#b25000">2</span>)
    <span style="color:#0b7285">print</span>(i)</code></pre>

```
苹果
香蕉
橘子
第 0 次
第 1 次
第 2 次
0
2
4
6
8
```

`range` 是左闭右开：`range(3)` 给 0、1、2，不给 3。三参数形式 `range(起, 止, 步长)`，步长可以是负数（倒着数）。`range` 返回的是序列，可以直接 `len`、可以下标、可以 `list` 化：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">range</span>(<span style="color:#b25000">5</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(<span style="color:#0b7285">range</span>(<span style="color:#b25000">5</span>)))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">list</span>(<span style="color:#0b7285">range</span>(<span style="color:#b25000">3</span>)))</code></pre>

```
[0, 1, 2, 3, 4]
5
[0, 1, 2]
```

遍历字典时拿到的是键，要拿值就再下标一次。这不是设计缺陷，是让你明确"我要的到底是键还是值"：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数表 = {<span style="color:#0a7d3f">"语文"</span>: <span style="color:#b25000">90</span>, <span style="color:#0a7d3f">"数学"</span>: <span style="color:#b25000">95</span>}
<span style="color:#9b2393;font-weight:600">for</span> 科目 <span style="color:#9b2393;font-weight:600">in</span> 分数表
    <span style="color:#0b7285">print</span>(科目, 分数表[科目])</code></pre>

```
语文 90
数学 95
```

想要"下标 + 元素"同时拿到，用 `enumerate`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">for</span> 对 <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">enumerate</span>([<span style="color:#0a7d3f">"a"</span>, <span style="color:#0a7d3f">"b"</span>])
    <span style="color:#0b7285">print</span>(对)</code></pre>

```
[0, 'a']
[1, 'b']
```

`enumerate` 返回的是"列表的列表"，每个元素是一个两元列表，用 `对[0]`、`对[1]` 取值。这就是 2.6 节说的"容器打印是调试格式"的实际影响，习惯就好。

想要"两个列表并排走"，直觉是 `zip`——但实测跑不通：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">for</span> 对 <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">zip</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>], [<span style="color:#0a7d3f">"x"</span>, <span style="color:#0a7d3f">"y"</span>])
    <span style="color:#0b7285">print</span>(对)</code></pre>

```
运行错误: 第0行: RuntimeError: C 后端不认识这个内建函数 "zip"（2 个实参） [E1099]
```

替代写法是退回下标：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 编号 = [<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]
<span style="color:#9b2393;font-weight:600">var</span> 名字 = [<span style="color:#0a7d3f">"x"</span>, <span style="color:#0a7d3f">"y"</span>]
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(编号))
    <span style="color:#0b7285">print</span>(编号[i], 名字[i])</code></pre>

```
1 x
2 y
```

这笔账要提前记：`zip` 在 5.17 原生后端没有接上，凡是想"并排走"的地方都改用下标。`enumerate` 反而能用，这两个别一起划掉。

### 4.5 repeat：重复固定次数

不想为了一句"重复三次"去写 `for i in range(3)`，用 `repeat`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code>repeat <span style="color:#b25000">3</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"加油"</span>)</code></pre>

```
加油
加油
加油
```

`repeat` 是软关键字，只在语句位置生效，所以它不影响你把 `repeat` 当变量名（虽然没必要）。它没有循环变量，需要下标就用 `for`。

### 4.6 break 与 continue

`break` 跳出整个循环，`continue` 跳过本次剩下的语句进入下一次。这两个词在 `while` 和 `for` 里都能用，也只影响最内层循环。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">10</span>)
    <span style="color:#9b2393;font-weight:600">if</span> i % <span style="color:#b25000">2</span> == <span style="color:#b25000">0</span>
        <span style="color:#9b2393;font-weight:600">continue</span>
    <span style="color:#9b2393;font-weight:600">if</span> i &gt; <span style="color:#b25000">7</span>
        <span style="color:#9b2393;font-weight:600">break</span>
    <span style="color:#0b7285">print</span>(i)</code></pre>

```
1
3
5
7
```

读这段代码的正确顺序：偶数跳过，奇数里大于 7 的退出，剩下的打印。`continue` 在前、`break` 在后，顺序换了结果就完全不同，这是初学者调循环时最常改错的地方。

### 4.7 match 与 case

`match` 是按值分派的多分支结构，比一长串 `if 变量 == 值` 清楚。每个分支写 `case 值`，兜底写 `else`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 命令 = <span style="color:#0a7d3f">"add"</span>
match 命令
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#0a7d3f">"add"</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"新增"</span>)
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#0a7d3f">"list"</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"列出"</span>)
    <span style="color:#9b2393;font-weight:600">else</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"未知命令"</span>)</code></pre>

```
新增
```

`switch` 是 `match` 的历史别名，功能相同。新代码一律用 `match`，因为 `impor fmt` 和 LSP 补全只认它。

`match` 目前是"值相等"的匹配，不做模式解构（不能 `case [a, b]`），这一点要提前认清，否则会想当然地写出编译器不认的代码。

### 4.8 陷阱

一、`if` 的条件必须真是布尔。`if len(列表)` 报错，要写 `if len(列表) > 0`。

二、`range` 左闭右开。想包含 10 要写 `range(1, 11)`。

三、遍历列表时不要边遍历边删元素。下标会错位，正确做法是收集要删的元素，循环结束后统一删，或者直接构造新列表。

四、`while` 里改条件变量要放在能被执行到的位置。放在 `continue` 之后，就会出现死循环。

五、`break` 只跳一层。两层循环需要退出时，用一个标志变量，或者把内层抽成函数直接 `return`。

### 4.9 停下来，聊两句

**作者独白：** 我写过一个 `while i < 10` 忘了加 `i += 1`。程序没崩，就那么转着，三十秒后被编辑器的闸门掐断，我还骂了一句"这编辑器真卡"。后来才知道那是它在替我踩刹车。

**问：** `range(1, 6)` 到底包含几个数？

**答：** 五个，1 到 5。左闭右开，和 Python 一样。这个"不包含右端"的设定会让你在写"第 1 到第 5 题"时少处理一题，检查一下。

**问：** 缩进块和花括号块能混着写吗？

**答：** 单个文件里别混。解析器认，但你以后读自己的代码会认不出来。

**问：** 循环里能定义函数吗？

**答：** 语法上可以，但每轮都新建一个，既慢又难读。要复用就写在循环外面。

### 4.10 过关标准

先跑 `impor run 自测.impor 4`，五题全绿。

1. 用 `if/elif/else` 写一个四档成绩判定，输入 0 到 100 之外的分数要提示"无效"。
2. 用 `while` 打印 1 到 100 之间所有能被 7 整除的数。
3. 用 `for` 和 `range` 算 1 到 100 的和，再用 `while` 算一遍，结果必须一致。
4. 用 `match` 实现一个四则运算命令行分派。
5. 说出为什么 `if 1` 会报错，以及正确的写法。


> **三分钟挑战 · 第 4 章**
> `for c in "abc"` 在你这台机器上跑几次？再把 `IMPOR_RUN_NATIVE=0` 加上跑一次。
> 答案和为什么在附录 G。


> **彩蛋 · 第 4 章**
> 终章 BOSS 战的第 ⑤ 问，`range(1, 3)` 只数到 2。你数人数的时候会踩这个。

这章做完了？去网页版判「第 4 章」那五道题——同一批题，判完盖章。

## 5 函数

> **事故速报 · 第 5 章**
> 他给方法加了 `self`。调用的时候，解释器说「需要 3 个参数」。
> 可他明明只传了两个。

**前置**　第 4 章　｜　**约**　45 分钟　｜　**学完能**　写出带默认参数、能返回多个值的函数，并用对闭包


### 事件：改了六遍的平均分

小满的成绩统计表要算六科平均。她没用函数，用的是最直接的办法：把公式复制了六遍。

第二天老师改了一处规则：总分要先减去缺考的科目。小满挨个改，改了六处。

第三天成绩发下来，语文那一栏的平均分明显不对。她自己查了半小时，最后发现：七处里，她改了六处，漏了一处——而且是藏在一个复制了三次的分支里的那一处。

那天下午她把这六段代码全部删掉，写了一个 `def 平均(总分, 人数)`。

"以后改一个地方就够了。"她说。

阿哲在旁边补了句："可你改规则的时候还是要找那一处啊。"

"找一处，比找六处便宜。"小满说，"而且漏掉的时候，我只漏一个地方。"

老周后来给这件事下了个结论，比我们俩说的都准：**复制粘贴不是省时间，是把一次修改变成了六次修改。**

这一章要讲的是：怎么把一段代码变成"一个名字 + 一份实现"，怎么让函数能互相传递、能记住状态、能自己调用自己。

一个函数最重要的品质不是"跑得对"，是"名字说完它干什么，别人就敢闭着眼调用"。

`平均(名单)` 这样的名字，你不用读实现就知道它返回一个数；`处理(数据)` 这样的名字，你读三遍实现也不敢保证它会改原数据。函数这一章的技术点不多，难的是养成"先想接口，再写实现"的顺序。

### 5.1 def 与 return

**打个比方：函数是一张菜谱。** 参数是菜谱要的食材，函数体是做菜的步骤，`return` 是最后端出来的那盘菜。写一次菜谱，可以照做一百次，每次换食材。

这个比方到哪儿会不准：菜谱做完就完了，函数可以被别处调用，也可以调用别的函数，还能调用自己（递归，见 5.6）。


函数用 `def` 定义，参数写在括号里，冒号（或花括号）开始函数体。没有 `return` 的函数返回 `none`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 打招呼(名字)
    <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"你好，"</span> + 名字

<span style="color:#9b2393;font-weight:600">def</span> 打印分隔线()
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"-"</span> * <span style="color:#b25000">20</span>)

<span style="color:#0b7285">print</span>(打招呼(<span style="color:#0a7d3f">"小明"</span>))
打印分隔线()</code></pre>

```
你好，小明
--------------------
```

`return` 可以提前结束函数，这在错误处理里非常有用：参数不合法就立刻 `return`，后面的主干代码不需要包在 `if` 里，可读性会好很多。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 除法(a, b)
    <span style="color:#9b2393;font-weight:600">if</span> b == <span style="color:#b25000">0</span>
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#9b2393;font-weight:600">none</span>
    <span style="color:#9b2393;font-weight:600">return</span> a / b

<span style="color:#0b7285">print</span>(除法(<span style="color:#b25000">10</span>, <span style="color:#b25000">2</span>))
<span style="color:#0b7285">print</span>(除法(<span style="color:#b25000">10</span>, <span style="color:#b25000">0</span>))</code></pre>

```
5.0
nil
```

**模块顶层也能 `return`。** 模块没有调用者，所以它不是"把值交回给谁"，而是**立刻结束整个程序，退出码 0**。做参数检查时特别顺手：条件不满足就 `return`，后面几百行业务代码一个字都不用改。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第一步：检查环境"</span>)
<span style="color:#9b2393;font-weight:600">if</span> getenv(<span style="color:#0a7d3f">"IMPOR_MODE"</span>, <span style="color:#0a7d3f">""</span>) == <span style="color:#0a7d3f">""</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"没有设置 IMPOR_MODE，先退出"</span>)
    <span style="color:#9b2393;font-weight:600">return</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第二步：正式开工（上面那个 return 走掉时，这一行不会出现）"</span>)</code></pre>

这条以前是编译器的坑：顶层 `return` 被当成"从 `int main()` 里返回一个结构体"，C 编译器报 `cannot cast 'struct <anonymous>' to 'int'`，整份脚本编不出来。现在编译器会把它降级成 `return 0;`，行为就是上面写的"提前收工、退出码 0"。

调用不存在的函数、或者参数个数不对，会得到 `E1099 函数需要 N 个参数`。这个错误信息会直接告诉你要几个、给了几个，照着改就行。

### 5.2 没有默认参数

这是全书第一个必须背下来的限制：**Impor 不支持默认参数**。写 `def f(a, b = 2)` 会在解析阶段直接报 `E2007 默认参数尚未实现`。

想要"可选参数"的效果，只有一条路：传 `none` 进来，函数内部判断。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 打印框(文本, 宽度)
    <span style="color:#9b2393;font-weight:600">var</span> 实际宽 = 宽度
    <span style="color:#9b2393;font-weight:600">if</span> 实际宽 == <span style="color:#9b2393;font-weight:600">none</span>
        实际宽 = <span style="color:#0b7285">len</span>(文本) + <span style="color:#b25000">4</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"+"</span> + <span style="color:#0a7d3f">"-"</span> * 实际宽 + <span style="color:#0a7d3f">"+"</span>)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"| "</span> + 文本 + <span style="color:#0a7d3f">" |"</span>)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"+"</span> + <span style="color:#0a7d3f">"-"</span> * 实际宽 + <span style="color:#0a7d3f">"+"</span>)

打印框(<span style="color:#0a7d3f">"Impor"</span>, <span style="color:#b25000">12</span>)</code></pre>

```
+------------+
| Impor |
+------------+
```

这段输出暴露了一个真实问题：中文和英文字符宽度不同，`len` 算的是字符数，不是显示宽度，所以框会歪。第 11 章会用标准库的文本宽度函数解决它。这里先记住模式：**没有默认参数，就用 none 当哨兵，函数内部兜底。**

### 5.3 函数是一等值

函数可以赋值给变量、放进列表、当参数传、当返回值返回。这条特性是所有"回调""策略""高阶函数"的基础。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 平方(x)
    <span style="color:#9b2393;font-weight:600">return</span> x * x

<span style="color:#9b2393;font-weight:600">var</span> f = 平方
<span style="color:#0b7285">print</span>(f(<span style="color:#b25000">5</span>))

<span style="color:#9b2393;font-weight:600">var</span> 操作表 = {<span style="color:#0a7d3f">"平方"</span>: 平方, <span style="color:#0a7d3f">"取反"</span>: lambda x: -x}
<span style="color:#0b7285">print</span>(操作表[<span style="color:#0a7d3f">"平方"</span>](<span style="color:#b25000">3</span>))
<span style="color:#0b7285">print</span>(操作表[<span style="color:#0a7d3f">"取反"</span>](<span style="color:#b25000">3</span>))</code></pre>

```
25
9
-3
```

把函数放进字典做分派，是写命令行工具和简易解释器时最省事的模式：键是命令名，值是处理函数，`match` 都可以省掉。

### 5.4 lambda

匿名函数用 `lambda`，单个参数直接写，多个参数要加括号。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 平方 = lambda x: x * x
<span style="color:#0b7285">print</span>(平方(<span style="color:#b25000">7</span>))

<span style="color:#9b2393;font-weight:600">var</span> 相加 = lambda (a, b): a + b
<span style="color:#0b7285">print</span>(相加(<span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>))</code></pre>

```
49
7
```

多参数忘了加括号会解析失败，实测报的是"意外的逗号"，跟参数个数毫无关系，非常容易被误导。记住这条形式规则就够了：**一个参数不括号，多个参数必括号。**

`lambda` 的函数体只能是一个表达式，要有 `if`、`for` 就得用 `def`。这一限制是刻意的，它保证了"看到 lambda 就知道它很短"。

### 5.5 闭包、nonlocal、global

函数内部可以定义函数，内层函数能读到外层的变量。但**要改**外层的变量，必须显式声明 `nonlocal`（改外层的局部变量）或 `global`（改全局变量），并且要用 `set`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 造计数器()
    <span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">def</span> 加一()
        <span style="color:#9b2393;font-weight:600">nonlocal</span> <span style="color:#9b2393;font-weight:600">set</span> n = n + <span style="color:#b25000">1</span>
        <span style="color:#9b2393;font-weight:600">return</span> n
    <span style="color:#9b2393;font-weight:600">return</span> 加一

<span style="color:#9b2393;font-weight:600">var</span> c = 造计数器()
<span style="color:#0b7285">print</span>(c(), c(), c())</code></pre>

```
1 2 3
```

`nonlocal set n = n + 1` 这一行浓缩了三件事：`nonlocal` 声明"我要改的是外层那个 n"，`set` 表示"这是写入不是声明"，`n + 1` 是读取旧值加一。漏掉 `nonlocal` 会得到一个只读的视图，写回去的值在函数退出后消失，症状是"计数器永远是 1"。

全局变量同理，用 `global set`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 总数 = <span style="color:#b25000">0</span>

<span style="color:#9b2393;font-weight:600">def</span> 累加(n)
    <span style="color:#9b2393;font-weight:600">global</span> <span style="color:#9b2393;font-weight:600">set</span> 总数 = 总数 + n

累加(<span style="color:#b25000">3</span>)
累加(<span style="color:#b25000">4</span>)
<span style="color:#0b7285">print</span>(总数)</code></pre>

```
7
```

全局变量在多线程下不安全，第 12 章会讲怎么用互斥锁或原子操作替代。

### 5.6 递归

递归的两个必要部件是"终止条件"和"向终止条件靠近的调用"。缺任何一个都会得到"递归太深"的错误。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 阶乘(n)
    <span style="color:#9b2393;font-weight:600">if</span> n &lt;= <span style="color:#b25000">1</span>
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">return</span> n * 阶乘(n - <span style="color:#b25000">1</span>)

<span style="color:#0b7285">print</span>(阶乘(<span style="color:#b25000">5</span>))
<span style="color:#0b7285">print</span>(阶乘(<span style="color:#b25000">10</span>))</code></pre>

```
120
3628800
```

斐波那契是练习"递归很慢"的经典例子，同样的逻辑用循环写快几个数量级：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 斐波那契(n)
    <span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(n)
        <span style="color:#9b2393;font-weight:600">var</span> t = a + b
        a = b
        b = t
    <span style="color:#9b2393;font-weight:600">return</span> a

<span style="color:#0b7285">print</span>(斐波那契(<span style="color:#b25000">10</span>))
<span style="color:#0b7285">print</span>(斐波那契(<span style="color:#b25000">30</span>))</code></pre>

```
55
832040
```

注意 `斐波那契(30)` 用循环瞬间出结果，用朴素递归要算几十万次。这不是 Impor 慢，是算法选错了。递归适合"问题天然分叉"的场景（树、目录遍历、分治），不适合"线性可累加"的场景。

### 5.7 类型注解：写给人看的约束

函数可以标类型，写法是参数名后面加冒号，返回值用 `->`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 取大(a: <span style="color:#0b7285">int</span>, b: <span style="color:#0b7285">int</span>) -&gt; <span style="color:#0b7285">int</span>
    <span style="color:#9b2393;font-weight:600">if</span> a &gt; b
        <span style="color:#9b2393;font-weight:600">return</span> a
    <span style="color:#9b2393;font-weight:600">return</span> b

<span style="color:#0b7285">print</span>(取大(<span style="color:#b25000">3</span>, <span style="color:#b25000">7</span>))</code></pre>

```
7
```

但 **`<T>` 这种泛型参数不行**，实测是 C 编译错：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 取大&lt;T&gt;(a, b)
    <span style="color:#9b2393;font-weight:600">if</span> a &gt; b
        <span style="color:#9b2393;font-weight:600">return</span> a
    <span style="color:#9b2393;font-weight:600">return</span> b</code></pre>

```
第 5 行: C 编译失败，未生成产物
```

C 编译器真正报的是 `';' expected (got "<")`；它前面那串 `_build_tmp/…:9866` 是生成的 C 文件名与行号，每次编译都不一样，所以这里只留稳定那一行。

要清楚类型注解现在的实际作用：**声明期占位，运行时不做类型约束**。同一个函数去掉注解，照样能接任意类型：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 取大(a, b)
    <span style="color:#9b2393;font-weight:600">if</span> a &gt; b
        <span style="color:#9b2393;font-weight:600">return</span> a
    <span style="color:#9b2393;font-weight:600">return</span> b

<span style="color:#0b7285">print</span>(取大(<span style="color:#0a7d3f">"apple"</span>, <span style="color:#0a7d3f">"banana"</span>))</code></pre>

```
banana
```

所以注解在这里的价值是文档：告诉读代码的人"这个函数对任何可比较的类型都成立"，同时让 `impor doc` 生成的签名更好看。真想约束类型，只能在函数开头自己判断并 `raise Exception`。

### 5.8 作用域速查

| 你在哪里 | 能读到什么 | 想改外层变量要写什么 |
|---|---|---|
| 模块顶层 | 全局 | 直接赋值 |
| 函数内 | 自己的局部 + 全局 | 改全局用 `global set` |
| 内层函数 | 自己的 + 外层的 + 全局 | 改外层用 `nonlocal set` |
| 类方法内 | 自己的 + `self` 的 + 全局 | 改对象字段用 `set self.x` |

一张表背后是一条规则：**读是自动的，写要声明。** 这条规则让"这个变量到底被谁改了"永远有答案。

### 5.9 yield：没有生成器，用列表代替

普通函数只能 `return` 一次。要"算一点、交一点"，很多语言用 `yield`。Impor 的词法表里也留着这个词，但它标着"预留，当前无语法"，实测写出来是这样：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 计数(n)
    <span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">while</span> i &lt; n
        <span style="color:#9b2393;font-weight:600">yield</span> i
        <span style="color:#9b2393;font-weight:600">set</span> i = i + <span style="color:#b25000">1</span></code></pre>

```
第 4 行: imporc 暂不支持 yield 生成器（参考实现的 coroutine 尚未移植），本脚本请用 impor run / impor build / --py 跑
第 4 行: 编译失败，不生成产物
```

这条提示本身是旧文案：它让你"用 impor run 跑"，可你正在用的就是 `impor run`；提到的 `--py` 开关在 5.17 也已经不存在。别按它说的试，试不出来。

**替代写法：先把结果收集成列表，再遍历。** 语义一样，只是少了惰性：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 偶数(表)
    <span style="color:#9b2393;font-weight:600">var</span> 结果 = []
    <span style="color:#9b2393;font-weight:600">for</span> x <span style="color:#9b2393;font-weight:600">in</span> 表
        <span style="color:#9b2393;font-weight:600">if</span> x % <span style="color:#b25000">2</span> == <span style="color:#b25000">0</span>
            结果.append(x)
    <span style="color:#9b2393;font-weight:600">return</span> 结果

<span style="color:#9b2393;font-weight:600">for</span> e <span style="color:#9b2393;font-weight:600">in</span> 偶数([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">6</span>])
    <span style="color:#0b7285">print</span>(e)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(偶数([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">6</span>])))</code></pre>

```
2
4
6
3
```

这里有个代价要说清：**列表必须一次性造完。** 数据量大时内存吃紧，几百万条就撑不住，`while true` 里不断追加更不行。

真需要"边算边处理"，就退回最朴素的做法——在循环里直接干活，不要为了套一层"生成器"再绕回来：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 表 = [<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">6</span>]
<span style="color:#9b2393;font-weight:600">for</span> x <span style="color:#9b2393;font-weight:600">in</span> 表
    <span style="color:#9b2393;font-weight:600">if</span> x % <span style="color:#b25000">2</span> == <span style="color:#b25000">0</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"处理"</span>, x)</code></pre>

```
处理 2
处理 4
处理 6
```

一句话总结：**5.17 没有 `yield`，凡是想用它的地方，要么先收集成 list，要么就在循环里直接处理。**


### 5.10 陷阱

一、默认参数不存在，别写 `b = 2`。

二、`lambda` 多参数必须加括号。

三、忘了 `return` 会得到 `none`，然后在下一行报"没有成员"或"类型不匹配"，报错位置离真正的错误很远。

四、函数名和变量名可以重名，后定义的覆盖前面的声明。这种覆盖不会警告，只会在运行时给你一个奇怪的错误，所以不要图省事把变量叫 `print`。

五、递归深度有限。处理上万层的结构（比如深目录、长链表）一定要改写成循环加显式栈。

### 5.11 停下来，聊两句

**作者独白：** 我想给函数加一个可选参数，照着报错提示 `E1099` 里的建议写了 `b = 2`，结果换来一条 `E2007 默认参数尚未实现`。同一套文档前后打我两次脸。从那以后，我学会了：修复建议也当参考，不当命令。

**问：** 函数没写 `return` 会返回什么？

**答：** `none`，不是 `0`。所以拿它去算加法会报类型错误，而不是悄悄算成 0，这是好事。

**问：** 递归能写多深？

**答：** 默认上限 3200 层，超了报错。真需要更深的递归，说明该改成循环了。

**问：** 什么时候该把代码抽成函数？

**答：** 第二次抄同一段代码的时候。第一次别抽，你还不知道它会长成什么样。

### 5.12 过关标准

先跑 `impor run 自测.impor 5`，五题全绿。第三题（闭包计数）最容易卡，卡住就回 5.5 节。

1. 写一个 `判断闰年(年)` 函数，返回布尔，能被 4 整除且不能被 100 整除，或能被 400 整除。
2. 写一个 `求和(列表)` 函数，不用 `sum_arr`。
3. 用闭包写一个"只能调用三次"的函数，第四次调用返回 `none`。
4. 用递归写"反转字符串"，再用循环写一遍。
5. 说出 `nonlocal set` 里三个词各自的作用。


> **三分钟挑战 · 第 5 章**
> 写一个 `def 加(a, b)`，再写成 `def 加(self, a, b)`，两种都调用一次。参数对得上吗？
> 答案和为什么在附录 G。


> **彩蛋 · 第 5 章**
> `lambda` 不带参数括号会报 `E2002`。这行字你现在不用记，等你真写了会想起来。

这章做完了？去网页版判「第 5 章」那五道题——同一批题，判完盖章。

## 6 容器：列表、字典、字符串

> **事故速报 · 第 6 章**
> 他边遍历列表边删元素，循环结束少了一半。
> 再跑一次，剩下的一半也不一样了——同一个程序，两次不同的答案。

**前置**　第 5 章　｜　**约**　50 分钟　｜　**学完能**　分清哪个函数改原表、哪个不改——这一章最值钱的就是这个


### 事件：排序排了三次都没生效

小满要做一张按分数排好的名单。

阿哲写了三行：

```
var 分数 = [78, 92, 65, 88]
arrsort(分数)
print(分数)
```

输出是 `[78, 92, 65, 88]`。

他以为文件没保存，重存了一次，重跑一遍，还是 `[78, 92, 65, 88]`。

他重启编辑器，再跑，还是原样。

他开始怀疑是缓存，删了缓存目录，重启，还是原样。

小满看不下去，说："你把 `arrsort` 的返回值打印出来看看。"

他把 `print(分数)` 改成 `print(arrsort(分数))`，屏幕上跳出 `[65, 78, 88, 92]`。

安静了大约十秒。

阿哲："……它是给我一个新的？"

"对。它不动你原来那张表。"

那十秒里他大概想了三件事：为什么没报错、为什么文档没写、为什么自己重启了三次。其实答案只有一个——**它从来没答应过要改原表，是他以为"排序"这个动词必然作用在原地。**

后来我们班有个暗号。谁写出排序没生效的代码，旁边的人就说一句："接一下返回值。"

这一章的工作就是把这些暗号一次讲完：哪些函数会动手改你的表，哪些只是递给你一份新的。它们长得一模一样，行为差了十万八千里。

这一章是全书的"深夜事故高发区"。

不是因为它难，而是因为它太常用，常用到你不会逐行检查。下面这三个场景，几乎每个 Impor 新手都会撞一次：写了 `arrremove(a, 0)` 想删第一个，结果程序报"找不到元素 0"；写了 `arrsort(a)` 想排序，结果输出还是乱的；遍历列表时顺手 `arrremove`，结果删一半跑一半。

三个事故的根子是同一个：**你以为它会动原表，其实它递给你一份新的。** 记住这句话，这一章就赢了一半。

### 6.1 列表的全景

**打个比方：列表是一排带编号的格子，编号从 0 开始；字典是一组带标签的抽屉。** 找第 3 个格子要写 `表[2]`——差一位是新手最常犯的错，不是你笨，是编号从 0 起。

这个比方到哪儿会不准：格子可以往里塞、往外抽，长度会变；而且同一排格子里能混装不同类型的值。


列表是最常用的容器。下面的表是全部与列表相关的内建函数，**"原地改"还是"返回新的"这一列是本章最重要的信息**，实测确认过。

| 函数 | 作用 | 是否改原列表 | 返回值 |
|---|---|---|---|
| `arrappend(a, v)` | 末尾追加 | 是 | 改后的列表 |
| `arrinsert(a, i, v)` | 在第 i 位插入 | 否 | 新列表 |
| `arrremove(a, v)` | 删除第一个等于 v 的元素 | 否 | 新列表 |
| `arrpop(a)` | 弹出末尾 | 是 | 被弹出的值 |
| `arrsort(a)` | 升序排序 | **是** | **None** |
| `arrrev(a)` | 反转 | 否 | 新列表 |
| `arrdup(a)` | 复制 | 否 | 新列表 |
| `arrfind(a, v)` | 找下标 | 否 | 下标或 -1 |
| `arrcount(a, v)` | 数出现次数 | 否 | 整数 |
| `len(a)` | 长度 | 否 | 整数 |
| `min_arr(a)` `max_arr(a)` `sum_arr(a)` | 极值与和 | 否 | 数字 |

还有一行不在表里，因为它是坏的：`arrfill(v, n)` 本该"造一个装 n 个 v 的列表"，实测返回 `[]`。要造这种列表，写循环：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 表 = []
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">3</span>)
    <span style="color:#0b7285">arrappend</span>(表, <span style="color:#b25000">0</span>)
<span style="color:#0b7285">print</span>(表)</code></pre>

```
[0, 0, 0]
```

这张表里藏着两个坑，实测都会让人怀疑人生。

第一个坑：`arrinsert` 和 `arrremove` **不修改原列表**，它们返回新列表。不接收返回值就等于什么都没做：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 队列 = [<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]
<span style="color:#0b7285">arrinsert</span>(队列, <span style="color:#b25000">1</span>, <span style="color:#b25000">9</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"忘了接收："</span>, 队列)

队列 = <span style="color:#0b7285">arrinsert</span>(队列, <span style="color:#b25000">1</span>, <span style="color:#b25000">9</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接收了："</span>, 队列)

队列 = <span style="color:#0b7285">arrremove</span>(队列, <span style="color:#b25000">9</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"删掉 9："</span>, 队列)</code></pre>

```
忘了接收： [3, 1, 2]
接收了： [3, 9, 1, 2]
删掉 9： [3, 1, 2]
```

第二个坑：`arrremove` 的参数是**值**不是下标。写 `arrremove(a, 0)` 是想"删掉第 0 个"，实际是"删掉等于 0 的元素"，如果没有元素等于 0，就报 `E1005 找不到元素：0`。要按下标删，用 `arrpop` 或者自己拼：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 删下标(列表, 下标)
    <span style="color:#9b2393;font-weight:600">var</span> 结果 = []
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(列表))
        <span style="color:#9b2393;font-weight:600">if</span> i != 下标
            <span style="color:#0b7285">arrappend</span>(结果, 列表[i])
    <span style="color:#9b2393;font-weight:600">return</span> 结果

<span style="color:#0b7285">print</span>(删下标([<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>], <span style="color:#b25000">1</span>))</code></pre>

```
[10, 30]
```

第三个坑正好相反，也更坑人：`arrsort` **真的改原列表**，而且**不返回新列表**（返回 `nil`）。全表就它一个"原地排序 + 无返回值"，和旁边几行的风格完全不一样：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = [<span style="color:#b25000">5</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">9</span>, <span style="color:#b25000">1</span>]
<span style="color:#0b7285">arrsort</span>(a)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"排完了："</span>, a)

<span style="color:#9b2393;font-weight:600">var</span> b = [<span style="color:#b25000">5</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">9</span>, <span style="color:#b25000">1</span>]
<span style="color:#9b2393;font-weight:600">var</span> c = <span style="color:#0b7285">arrsort</span>(b)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接收后："</span>, c)</code></pre>

```
排完了： [1, 2, 5, 9]
接收后： nil
```

所以 `arrsort` 的正确写法是**不接收返回值**。一旦写成 `c = arrsort(b)`：b 被排好了，c 变成 `nil`，后面再用 `len(c)` 就报 `TypeError: len 需要字符串、数组或字典 [E1002]`。

把这张表压成一句话记：**会动原列表的是 `arrappend`、`arrpop`、`arrsort`，其余全部返回新列表。** 拿不准的时候，就写成 `x = 函数(x)`——对除 `arrsort` 以外的都成立。

`arrappend` 既原地追加又返回列表，所以两种写法都对。建议统一用"不接收返回值"的写法，避免误以为它返回的是一个新列表。`arrsort` 则相反：接不接效果一样，但接了会拿到 `None`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = []
<span style="color:#0b7285">arrappend</span>(a, <span style="color:#b25000">1</span>)
<span style="color:#0b7285">arrappend</span>(a, <span style="color:#b25000">2</span>)
<span style="color:#0b7285">print</span>(a)</code></pre>

```
[1, 2]
```

### 6.2 索引与切片

索引从 0 开始。切片是 `a[起:止:步]`，左闭右开，省略哪一段就从头/到尾/步长 1。

**先说一条最容易撞墙的**：列表的**单个负下标不支持**。`a[-1]` 想取最后一个，直接报错：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = [<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>, <span style="color:#b25000">40</span>, <span style="color:#b25000">50</span>]
<span style="color:#0b7285">print</span>(a[-<span style="color:#b25000">1</span>])</code></pre>

```
运行错误: 第0行: IndexError: list index out of range [E1003]
  为什么： 下标超出了容器的有效范围（Impor 下标从 0 开始，不支持负数下标）。
```

注意那个"第0行"：运行期错误的行号是这块的老毛病，同一条错误不同次跑有时报 `第0行`、有时报真实行号。**别拿它定位**，靠报错里的类型和消息找代码。

要取最后一个，写 `a[len(a) - 1]`。

**但切片里的负数能用**，这是个奇怪的半成品状态：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = [<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>, <span style="color:#b25000">40</span>, <span style="color:#b25000">50</span>]
<span style="color:#0b7285">print</span>(a[<span style="color:#b25000">0</span>], a[<span style="color:#b25000">4</span>], a[<span style="color:#0b7285">len</span>(a) - <span style="color:#b25000">1</span>])
<span style="color:#0b7285">print</span>(a[<span style="color:#b25000">1</span>:<span style="color:#b25000">3</span>])
<span style="color:#0b7285">print</span>(a[:<span style="color:#b25000">2</span>])
<span style="color:#0b7285">print</span>(a[<span style="color:#b25000">3</span>:])
<span style="color:#0b7285">print</span>(a[::<span style="color:#b25000">2</span>])
<span style="color:#0b7285">print</span>(a[-<span style="color:#b25000">2</span>:])</code></pre>

```
10 50 50
[20, 30]
[10, 20]
[40, 50]
[10, 30, 50]
[40, 50]
```

切片永远返回新列表，不会影响原列表，所以它可以放心地用来"取一部分做处理"。

字符串在这一点上比列表宽松：**单负下标也能用**。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#0a7d3f">"Impor"</span>
<span style="color:#0b7285">print</span>(s[<span style="color:#b25000">0</span>], s[-<span style="color:#b25000">1</span>])
<span style="color:#0b7285">print</span>(s[<span style="color:#b25000">1</span>:<span style="color:#b25000">3</span>])
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(s))</code></pre>

```
I r
mp
5
```

记住这条不一致：**字符串 `s[-1]` 行，列表 `a[-1]` 不行。** 跨语言迁移过来的人最容易在这里栽，因为它不报"语法错"，只在运行时炸。

### 6.3 字典

字典是键值对，键必须是字符串。取值用下标，取不到会报错；不确定有没有就用 `get` 给默认值。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 分数 = {<span style="color:#0a7d3f">"语文"</span>: <span style="color:#b25000">90</span>, <span style="color:#0a7d3f">"数学"</span>: <span style="color:#b25000">95</span>}
<span style="color:#0b7285">print</span>(分数[<span style="color:#0a7d3f">"语文"</span>])
<span style="color:#0b7285">print</span>(分数.get(<span style="color:#0a7d3f">"英语"</span>, <span style="color:#b25000">0</span>))
<span style="color:#0b7285">print</span>(分数.get(<span style="color:#0a7d3f">"数学"</span>, <span style="color:#b25000">0</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(分数))</code></pre>

```
90
0
95
2
```

`get` 与下标的区别就是"取不到时是报错还是给默认值"。写统计程序时，`计数表[词] += 1` 这种写法在第一次遇到某个词时会报错，正确写法是 `计数表[词] = 计数表.get(词, 0) + 1`。这一行是词频统计的核心，第 17 章会用到。

其余常用操作：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> d = {<span style="color:#0a7d3f">"a"</span>: <span style="color:#b25000">1</span>}
d[<span style="color:#0a7d3f">"b"</span>] = <span style="color:#b25000">2</span>
<span style="color:#0b7285">print</span>(d.has(<span style="color:#0a7d3f">"a"</span>), d.has(<span style="color:#0a7d3f">"c"</span>))
<span style="color:#0b7285">print</span>(d.keys())
<span style="color:#0b7285">print</span>(d.values())
d[<span style="color:#0a7d3f">"a"</span>] = <span style="color:#b25000">100</span>
<span style="color:#0b7285">print</span>(d)</code></pre>

```
True False
['a', 'b']
[1, 2]
{'a': 100, 'b': 2}
```

`keys()` 和 `values()` 返回列表，顺序与插入顺序一致。要给字典排序，先取键排好再按序遍历，不要指望字典自己保序（它保序，但依赖这个特性写业务逻辑会让代码很脆）。

### 6.4 字符串函数

字符串的所有操作都是内建函数，没有方法。下面这张表覆盖日常九成场景。

| 需求 | 写法 | 说明 |
|---|---|---|
| 长度 | `len(s)` | 字符数，不是字节数 |
| 大小写 | `upper(s)` `lower(s)` | 只对拉丁字母有效 |
| 去空白 | `trim(s)` | 去两端空白 |
| 分割 | `strsplit(s, 分隔符)` | 返回列表 |
| 拼接 | `strjoin(列表, 分隔符)` | 与上面互为逆操作 |
| 替换 | `strreplace(s, 旧, 新)` | 全部替换 |
| 查找 | `strfind(s, 子串)` | 返回下标或 -1 |
| 判断前后缀 | `strstart(s, 前)` `strend(s, 后)` | 返回布尔 |
| 截取 | `strcut(s, 起, 止)` | 左闭右开 |
| 补位 | `strpad(s, 宽度, 填充符)` | 常用于数字对齐 |
| 计数 | `strcount(s, 子串)` | 出现次数 |
| 转数字 | `to_num(s)` | 失败会报错 |
| 转字符串 | `to_str(值)` | 任何值都能转 |

一组组合技，把"读一行 CSV"演示清楚：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 行 = <span style="color:#0a7d3f">"小明,88,95,79"</span>
<span style="color:#9b2393;font-weight:600">var</span> 格 = <span style="color:#0b7285">strsplit</span>(行, <span style="color:#0a7d3f">","</span>)
<span style="color:#0b7285">print</span>(格)
<span style="color:#0b7285">print</span>(格[<span style="color:#b25000">0</span>], <span style="color:#0b7285">to_num</span>(格[<span style="color:#b25000">1</span>]) + <span style="color:#0b7285">to_num</span>(格[<span style="color:#b25000">2</span>]))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">strjoin</span>([<span style="color:#0a7d3f">"a"</span>, <span style="color:#0a7d3f">"b"</span>, <span style="color:#0a7d3f">"c"</span>], <span style="color:#0a7d3f">"-"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">strpad</span>(<span style="color:#0a7d3f">"7"</span>, <span style="color:#b25000">3</span>, <span style="color:#0a7d3f">"0"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">strstart</span>(行, <span style="color:#0a7d3f">"小明"</span>), <span style="color:#0b7285">strfind</span>(行, <span style="color:#0a7d3f">"88"</span>), <span style="color:#0b7285">strcount</span>(行, <span style="color:#0a7d3f">","</span>))</code></pre>

```
['小明', '88', '95', '79']
小明 183
a-b-c
007
True 3 3
```

`strsplit` 的结果永远是字符串列表，数字要自己用 `to_num` 转。这是动态类型语言的常态：文本进来时都是字符串，什么时候转、转错了怎么办，是你必须显式决定的事。

### 6.5 遍历套路

三个高频模式，背下来比临时查文档快。先补一条不成立的做法，因为它长得跟模式一一模一样：

**字符串别用 `for` 遍历。** `for c in "abc"` 在默认路径上一次都不执行，不报错、不警告，退出码 0；强制走解释器（`IMPOR_RUN_NATIVE=0`）又会执行三次。`len("abc")` 老老实实给你 3，循环给你 0——两个数字互相矛盾，但程序不会替你说一声。要逐字符走，就用模式一的下标循环，或者 `while i < len(s)` 里取 `s[i]`。细节和两条路的实测输出在 2.4 节末尾。

模式一：带下标遍历。用 `for i in range(len(a))`，比 `enumerate` 更直接，因为下标就是整数：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 名单 = [<span style="color:#0a7d3f">"小明"</span>, <span style="color:#0a7d3f">"小红"</span>, <span style="color:#0a7d3f">"小刚"</span>]
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(名单))
    <span style="color:#0b7285">print</span>(i + <span style="color:#b25000">1</span>, 名单[i])</code></pre>

```
1 小明
2 小红
3 小刚
```

模式二：边遍历边累计。累加器必须先声明在循环外，声明在循环内会每次清零：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 总分 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> 分 <span style="color:#9b2393;font-weight:600">in</span> [<span style="color:#b25000">88</span>, <span style="color:#b25000">92</span>, <span style="color:#b25000">79</span>]
    总分 += 分
<span style="color:#0b7285">print</span>(总分, 总分 / <span style="color:#b25000">3</span>)</code></pre>

```
259 86.33333333333333
```

模式三：构造新列表。先声明空列表，循环里 `arrappend`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 及格名单 = []
<span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> [{<span style="color:#0a7d3f">"名"</span>: <span style="color:#0a7d3f">"小明"</span>, <span style="color:#0a7d3f">"分"</span>: <span style="color:#b25000">88</span>}, {<span style="color:#0a7d3f">"名"</span>: <span style="color:#0a7d3f">"小红"</span>, <span style="color:#0a7d3f">"分"</span>: <span style="color:#b25000">55</span>}]
    <span style="color:#9b2393;font-weight:600">if</span> 人[<span style="color:#0a7d3f">"分"</span>] &gt;= <span style="color:#b25000">60</span>
        <span style="color:#0b7285">arrappend</span>(及格名单, 人[<span style="color:#0a7d3f">"名"</span>])
<span style="color:#0b7285">print</span>(及格名单)</code></pre>

```
['小明']
```

### 6.6 嵌套与比较

列表和字典可以任意嵌套，取值就一层层下标。嵌套超过三层，就应该定义一个类或者用扁平的表结构，否则代码会变成 `数据["班级"][0]["学生"][2]["分数"]` 这种没人愿意读的东西。

容器比较是深比较，逐个元素比：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>] == [<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>])
<span style="color:#0b7285">print</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>] == [<span style="color:#b25000">1</span>, <span style="color:#b25000">3</span>])
<span style="color:#0b7285">print</span>({<span style="color:#0a7d3f">"a"</span>: <span style="color:#b25000">1</span>} == {<span style="color:#0a7d3f">"a"</span>: <span style="color:#b25000">1</span>})
<span style="color:#0b7285">print</span>([] == [])</code></pre>

```
True
False
True
True
```

`==` 比的是内容不是身份，所以判断"两个列表是不是一样"直接写 `==` 就行，不用自己写循环。

### 6.7 陷阱

一、`arrremove` 按值删，不按下标。

二、`arrinsert` 返回新列表，必须接收。

三、`get` 不给默认值等于下标，取不到一样报错。

四、遍历时删除元素会错位。先收集再删，或者构造新列表。

五、字符串不能用 `+` 拼数字。`"年龄" + 14` 报 `E1002`，要写 `"年龄" + to_str(14)` 或直接用插值 `"年龄{14}"`。

六、切片不检查越界的方向。`a[5:2]` 返回空列表而不是报错，所以"切片结果为空"不等于"数据有问题"，也可能只是起点比终点大。

### 6.8 停下来，聊两句

**作者独白：** `arrsort` 那次我排查了两个小时。改完代码没效果，我以为是编辑器缓存，重启了三次，最后怀疑到文件没保存。真相是：`arrsort(a)` 返回一个新表，`a` 从头到尾没动过。我一直在看一个从来没被修改过的变量。

**问：** 为什么非要返回新表，直接改不行吗？

**答：** 这是刻意的取舍：不改调用者的数据，就不会出现"我只是想排序，结果原表被改了"这种事故。代价是你得记住哪些函数会动手。

**问：** 想原地排序怎么办？

**答：** `set a = arrsort(a)`。把返回值接回来，就是"原地"了。

**问：** 遍历列表时删元素为什么会错？

**答：** 删完后下标整体前移，你的循环还按旧位置走，就会漏掉元素。要删就先记下要删的值，遍历完再统一处理。

### 6.9 过关标准

先跑 `impor run 自测.impor 6`。6-2 和 6-4 这两题就是在验"谁改原表"，写错了说明 6.1 的表还没进脑子。

1. 说出三个会原地修改列表的函数，和三个返回新列表的函数。
2. 用 `strsplit` 和 `to_num` 把 `"1,2,3"` 变成整数和 6。
3. 写一个函数，接收名字列表，返回"按长度排序"的新列表（提示：`std.sort.sort_by`）。
4. 用字典统计一段文本里每个字出现的次数。
5. 解释为什么 `arrremove(a, 0)` 可能报错，并给出按下标删除的正确写法。

### 彩蛋二｜少了一个人，为什么没人喊

同一份成绩表，用字典装的时候，42 个人算出来 41 行，程序一声不吭。换成类之后，同样的键写错，程序当场报错。

问题：类到底多知道了什么，让它能"喊出来"？字典真的什么都没记吗？

提示：第 7 章开头那件事。答案见附录 G。

> **三分钟挑战 · 第 6 章**
> `strsplit("abc", "")` 想按字符拆开，会发生什么？
> 答案和为什么在附录 G。


> **彩蛋 · 第 6 章**
> `arrsort` 不动原表，`arrpop` 动。两个函数，一个客气，一个不客气。

这章做完了？去网页版判「第 6 章」那五道题——同一批题，判完盖章。



## 第三部分 工程化

到这里，代码开始有"生命周期"了：你会改它、别人会读它、三个月后的你会恨现在的你。

工程化听起来很虚，落到这门语言上就三件具体的事：把数据和操作它的方法放在一起（类）、出错时让程序死得明白（异常）、把一坨代码切成能各自独立修改的块（模块）。

这三件事都有"过度使用"的版本：为了继承而继承、为了捕获而捕获、为了分层而分层。书里会在每个地方给一条"什么时候不该用"的判断线。

## 7 类、struct、enum 与契约

> **事故速报 · 第 7 章**
> 他在方法末尾写 `return this`，想把对象自己交出去。
> 报错说：变量 `this` 未定义。他确认了三遍，自己没拼错。

**前置**　第 6 章　｜　**约**　55 分钟　｜　**学完能**　写出一个带继承、能被 `sealed` 拦住的类，并用 `self` 指代自己


### 事件：一个键名让一个人消失

统计班里 42 个人的成绩，出来只有 41 行。

少的那个人既没缺考也没转走。小满把原始数据翻了三遍，人在里面。

问题出在一个字典上。传参的时候写的是：

```
{"姓名": "林一", "分数": 88}
```

到了取分数的地方，写成了 `s["分数"]`——但那个字典是某个中间函数造出来的，里面那个键被写成了 `"分数 "`，多了一个空格。

用 `get(键, 默认值)` 取，取不到就给 0。于是这个人安安静静地变成了 0 分，没有报错，没有警告，就是少了一行。

小满盯着屏幕说了一句："它为什么不告诉我？"

老周说："因为你从来没告诉它，这个字典长什么样。"

那天之后，我们把这类"到处传的字典"改成了类。字段写死在类里，拼错一个字母，程序当场报错，而不是让一个人凭空消失。

这就是类的真正好处。它不是"面向对象"这四个字，它是**让错误发生在写代码时，而不是发成绩时**。

### 7.1 一个最小的类

**打个比方：类是户型图，对象是照图盖出来的房子。** 字段是房子里的家具，方法是房子里能做的动作（开灯、关窗）。一张图可以盖很多套房子，每套房子的家具摆放各自不同。

这个比方到哪儿会不准：房子盖好不能改结构，对象可以随时加字段、换值；类本身也是可以被继承、被约束的东西（7.7 起的契约层就是干这个的）。


类是"把数据和行为绑在一起"的工具。Impor 的类用 `class` 声明，字段用 `var` 声明在类体里，方法就是类体里的 `def`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 学生
    <span style="color:#9b2393;font-weight:600">var</span> 姓名 = <span style="color:#0a7d3f">""</span>
    <span style="color:#9b2393;font-weight:600">var</span> 分数 = <span style="color:#b25000">0</span>

    <span style="color:#9b2393;font-weight:600">def</span> __init__(名字, 分数)
        <span style="color:#9b2393;font-weight:600">set</span> self.姓名 = 名字
        <span style="color:#9b2393;font-weight:600">set</span> self.分数 = 分数

    <span style="color:#9b2393;font-weight:600">def</span> 等级()
        <span style="color:#9b2393;font-weight:600">if</span> self.分数 &gt;= <span style="color:#b25000">90</span>
            <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"优"</span>
        <span style="color:#9b2393;font-weight:600">if</span> self.分数 &gt;= <span style="color:#b25000">60</span>
            <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"及格"</span>
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"不及格"</span>

<span style="color:#9b2393;font-weight:600">var</span> 小明 = <span style="color:#9b2393;font-weight:600">new</span> 学生(<span style="color:#0a7d3f">"小明"</span>, <span style="color:#b25000">92</span>)
<span style="color:#0b7285">print</span>(小明.姓名, 小明.分数, 小明.等级())</code></pre>

```
小明 92 优
```

三件事要记住。
`new` 是创建对象的关键字，写 `学生("小明", 92)` 不会创建对象。`__init__` 是构造时自动调用的特殊方法，参数直接跟在 `new 类名(...)` 的括号里。方法内部访问自己的字段必须写 `self.字段名`，省略 `self` 会被当成局部变量，然后报"变量未定义"。

`__init__` 不是必须的。不写它就得到所有字段都是默认值的对象，之后可以手动赋值：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 计数框
    <span style="color:#9b2393;font-weight:600">var</span> 值 = <span style="color:#b25000">0</span>

<span style="color:#9b2393;font-weight:600">var</span> c = <span style="color:#9b2393;font-weight:600">new</span> 计数框()
<span style="color:#0b7285">print</span>(c.值)
<span style="color:#9b2393;font-weight:600">set</span> c.值 = c.值 + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(c.值)</code></pre>

```
0
1
```

注意类体不能完全为空。实测写一个只有 `class 空类` 的声明会报语法错误，因为解析器期望类体里有内容。实在需要一个空类，加一个用不到的字段或者一个空方法。

### 7.2 self（没有 this）

`self` 是当前对象的引用，属于方法体里天生就有的名字，不用声明、不用参数传。就这一个，没有第二个写法。

**`this` 不存在。** 有些旧资料说它是 `self` 的软关键字别名，实测不成立：写 `return this` 会直接报 `NameError: 变量 this 未定义 [E1008]`，默认路径和解释器都一样，报错信息还会提醒你"Impor 不做隐式全局，名字必须先声明"。所以从 C++、Java、C# 过来的人，第一件要改掉的手感就是别打 `this`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 点
    <span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">var</span> y = <span style="color:#b25000">0</span>

    <span style="color:#9b2393;font-weight:600">def</span> 移动(dx, dy)
        <span style="color:#9b2393;font-weight:600">set</span> self.x = self.x + dx
        <span style="color:#9b2393;font-weight:600">set</span> self.y = self.y + dy
        <span style="color:#9b2393;font-weight:600">return</span> self

<span style="color:#9b2393;font-weight:600">var</span> p = <span style="color:#9b2393;font-weight:600">new</span> 点()
p.移动(<span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>)
<span style="color:#0b7285">print</span>(p.x, p.y)
<span style="color:#0b7285">print</span>(p.移动(<span style="color:#b25000">1</span>, <span style="color:#b25000">1</span>).移动(<span style="color:#b25000">2</span>, <span style="color:#b25000">2</span>).x)</code></pre>

```
3 4
6
```

`return self` 返回对象自己（`self` 就是一个普通值，能被返回、能被传参），所以链式调用 `p.移动(1,1).移动(2,2)` 成立，第二行拿到的是 6：从 3 出发，先加 1 再加 2。这是写法习惯，不是语法要求——大多数方法直接 `return` 结果更清楚。

> **小剧场 · 凌晨一点的第四遍**
> 阿哲：我把 `this` 换成 `self` 了，还是红。
> 老周：红在哪一行？
> 阿哲：第七行，`return this`——我改了一半。
> 老周：那就对了。它不是嫌你写得不好，是压根没这个字。

这段对话的重点不是"改对就行"，而是**报错指的那一行，往往就是你留在原地的旧习惯**。从 C++ 过来的人，手上会先打出 `this`；从 Python 过来的人，会先打出 `self`。Impor 只认后者。

### 7.3 继承与 super

子类在类名后的括号里写父类。子类自动拥有父类的字段和方法，重写同名方法就是覆盖。要在子类里调用父类的实现，用 `super().方法名(参数)`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 动物
    <span style="color:#9b2393;font-weight:600">var</span> 类别 = <span style="color:#0a7d3f">"动物"</span>

    <span style="color:#9b2393;font-weight:600">def</span> __init__(名字)
        <span style="color:#9b2393;font-weight:600">set</span> self.名字 = 名字

    <span style="color:#9b2393;font-weight:600">def</span> 介绍()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"我是"</span> + self.名字

    <span style="color:#9b2393;font-weight:600">def</span> 叫()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"..."</span>

<span style="color:#9b2393;font-weight:600">class</span> 狗(动物)
    <span style="color:#9b2393;font-weight:600">def</span> __init__(名字, 品种)
        <span style="color:#9b2393;font-weight:600">super</span>().__init__(名字)
        <span style="color:#9b2393;font-weight:600">set</span> self.品种 = 品种

    <span style="color:#9b2393;font-weight:600">def</span> 叫()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"汪"</span>

<span style="color:#9b2393;font-weight:600">var</span> d = <span style="color:#9b2393;font-weight:600">new</span> 狗(<span style="color:#0a7d3f">"旺财"</span>, <span style="color:#0a7d3f">"中华田园犬"</span>)
<span style="color:#0b7285">print</span>(d.介绍())
<span style="color:#0b7285">print</span>(d.叫())
<span style="color:#0b7285">print</span>(d.品种, d.类别)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(d))</code></pre>

```
我是旺财
汪
中华田园犬 动物
狗
```

这段输出验证了三件事：`super().__init__(名字)` 能正确初始化父类字段；子类没定义 `介绍` 也能调，继承生效；`type(d)` 返回 `狗` 而不是 `动物`，说明对象记住了自己的真实类型。

继承只有一条纪律：**只用来表达"是一种"，不要用来复用代码。** "狗是一种动物"可以继承；"这个工具类有几个函数我想复用"应该用模块或者组合，否则你会在半年后得到一棵十四层深的继承树，改一个字段要翻七个文件。

### 7.4 struct：只装字段的轻结构

`struct` 是"只有字段、没有方法"的简化类型，适合当数据记录用，比如坐标、颜色、配置项。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code>struct 坐标
    <span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">var</span> y = <span style="color:#b25000">0</span>

<span style="color:#9b2393;font-weight:600">var</span> p = <span style="color:#9b2393;font-weight:600">new</span> 坐标(<span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>)
<span style="color:#0b7285">print</span>(p.x, p.y)
<span style="color:#9b2393;font-weight:600">set</span> p.x = <span style="color:#b25000">10</span>
<span style="color:#0b7285">print</span>(p.x)</code></pre>

```
3 4
10
```

实测确认一个限制：struct 体内只能声明字段，写方法会报 `struct 体内只能声明字段（var 字段名 = 默认值）`。需要行为就用 class，不需要行为就用 struct，判断标准是"这个东西有没有动作"。

### 7.5 enum：给数字起名字

枚举用 `enum` 声明，成员用点访问。实测它底层就是整数，所以打印出来是数字而不是名字。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code>enum 等级 { 优, 良, 及格 }

<span style="color:#9b2393;font-weight:600">var</span> 档 = 等级.良
<span style="color:#0b7285">print</span>(档, <span style="color:#0b7285">type</span>(档))

match 档
    <span style="color:#9b2393;font-weight:600">case</span> 等级.优
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"90 以上"</span>)
    <span style="color:#9b2393;font-weight:600">case</span> 等级.良
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"80 到 89"</span>)
    <span style="color:#9b2393;font-weight:600">else</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"其它"</span>)</code></pre>

```
1 int
80 到 89
```

这一输出说明两件事：枚举成员从 0 开始编号（优=0、良=1、及格=2），所以打印 `等级.良` 得到 `1`；`match` 的 `case 等级.良` 是拿整数值去比，能正确命中。

枚举的价值不在运行时，在代码可读性：`case 等级.良` 比 `case 1` 清楚一百倍，而且改编号时只改一处。

### 7.6 type：判断类型

老文档里"判断类型"写的是 `have` 运算符，但**它不在 5.17 的语法表里**（语法条目表里压根没有 `have` 这一条），敲进去是解析器报错：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#b25000">1</span> have <span style="color:#0b7285">int</span>, <span style="color:#0a7d3f">"s"</span> have <span style="color:#0b7285">str</span>)</code></pre>

```
第 1 行: 期望  )  实际  have
第 1 行: 编译失败，不生成产物
```

能用的办法是 `type()`，它返回类型名的字符串：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(<span style="color:#b25000">1</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(<span style="color:#0a7d3f">"s"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(<span style="color:#b25000">1.5</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>([<span style="color:#b25000">1</span>]))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>({<span style="color:#0a7d3f">"a"</span>: <span style="color:#b25000">1</span>}))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(<span style="color:#9b2393;font-weight:600">true</span>))</code></pre>

```
int
str
float
list
dict
bool
```

于是"判断是不是整数"就变成比字符串：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">42</span>
<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">type</span>(x) == <span style="color:#0a7d3f">"int"</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"是整数"</span>)</code></pre>

```
是整数
```

自定义类返回的是类名，**但不带继承链**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 动物
    <span style="color:#9b2393;font-weight:600">var</span> 类别 = <span style="color:#0a7d3f">"动物"</span>

<span style="color:#9b2393;font-weight:600">class</span> 狗(动物)
    <span style="color:#9b2393;font-weight:600">var</span> 品种 = <span style="color:#0a7d3f">""</span>

<span style="color:#9b2393;font-weight:600">var</span> d = <span style="color:#9b2393;font-weight:600">new</span> 狗()
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">type</span>(d))</code></pre>

```
狗
```

`type(d)` 只告诉你"狗"，不会告诉你它同时也是"动物"。所以想做"这个参数是不是我要的那类东西"，只能接受"精确类名相等"；要判归属，就自己给类加一个标记字段（比如 `var 门类 = "动物"`），判断时读那个字段。

### 7.7 契约：interface 与 implements

继承回答的是"我是什么"，契约回答的是"我必须会什么"。

`interface` 不是类，它是一份清单：只写方法的名字和参数，不写实现。`implements` 是签名——"我答应做到"。清单没做全，程序在跑起来之前就被拦下。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">interface</span> 形状
    <span style="color:#9b2393;font-weight:600">def</span> 面积()
    <span style="color:#9b2393;font-weight:600">def</span> 周长()

<span style="color:#9b2393;font-weight:600">class</span> 圆 <span style="color:#9b2393;font-weight:600">implements</span> 形状
    <span style="color:#9b2393;font-weight:600">var</span> r = <span style="color:#b25000">1</span>

    <span style="color:#9b2393;font-weight:600">def</span> __init__(半径)
        <span style="color:#9b2393;font-weight:600">set</span> self.r = 半径

    <span style="color:#9b2393;font-weight:600">def</span> 面积()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">3.14</span> * self.r * self.r

    <span style="color:#9b2393;font-weight:600">def</span> 周长()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">2</span> * <span style="color:#b25000">3.14</span> * self.r

<span style="color:#9b2393;font-weight:600">var</span> c = <span style="color:#9b2393;font-weight:600">new</span> 圆(<span style="color:#b25000">2</span>)
<span style="color:#0b7285">print</span>(c.面积(), c.周长())</code></pre>

```
12.56 12.56
```

少实现一个方法会怎样。把 `周长` 删掉再跑：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">interface</span> 形状
    <span style="color:#9b2393;font-weight:600">def</span> 面积()
    <span style="color:#9b2393;font-weight:600">def</span> 周长()

<span style="color:#9b2393;font-weight:600">class</span> 方 <span style="color:#9b2393;font-weight:600">implements</span> 形状
    <span style="color:#9b2393;font-weight:600">def</span> 面积()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">1</span>

<span style="color:#9b2393;font-weight:600">var</span> f = <span style="color:#9b2393;font-weight:600">new</span> 方()
<span style="color:#0b7285">print</span>(f.面积())</code></pre>

```
第5行: ContractError: 方 声明 implements 形状，但没有实现 周长 [E1014]
```

它给了文件名、行号，点名缺席的是哪个方法，后面还跟「为什么 / 修复 / 文档」三段：接口里列出的每个方法都得有真实现，只声明不实现会把契约变成空话；补齐或者把接口从 implements 里去掉。程序一行都没执行，你就已经知道哪里欠账。

接口里只能有方法签名，往里塞字段会被当场挑出来：

```
impor:   [FAIL] 类型 e4.impor:1:1 interface 形状 不能有字段（边数）；接口只声明方法签名
impor:   [FAIL] 类型 e4.impor:6:9 形状 是 interface，不能 new；new 一个实现它的类
```

注意第二行：接口不能被 `new`。接口只是承诺，承诺本身不能拿来用。

一句纪律：**接口里只放不会变的行为。** 接口是最贵的承诺，改一个方法等于改所有实现它的类。宁可少写一个接口，也不要写一个将来不得不删的接口。

### 7.8 abstract：半成品类

抽象类是半成品：有字段、有已经写好的方法，也可以留几个只有签名的方法，交给子类填。它自己不能被 `new`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">abstract</span> <span style="color:#9b2393;font-weight:600">class</span> 动物
    <span style="color:#9b2393;font-weight:600">var</span> 名字 = <span style="color:#0a7d3f">""</span>

    <span style="color:#9b2393;font-weight:600">abstract</span> <span style="color:#9b2393;font-weight:600">def</span> 叫()

    <span style="color:#9b2393;font-weight:600">def</span> 介绍()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"我是"</span> + self.名字 + <span style="color:#0a7d3f">"，"</span> + self.叫()

<span style="color:#9b2393;font-weight:600">class</span> 猫(动物)
    <span style="color:#9b2393;font-weight:600">def</span> 叫()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"喵"</span>

<span style="color:#9b2393;font-weight:600">var</span> m = <span style="color:#9b2393;font-weight:600">new</span> 猫()
<span style="color:#9b2393;font-weight:600">set</span> m.名字 = <span style="color:#0a7d3f">"咪咪"</span>
<span style="color:#0b7285">print</span>(m.介绍())</code></pre>

```
我是咪咪，喵
```

两个细节是硬的。第一，`abstract def 叫()` 只写签名不写函数体：写完括号直接换行，下一行不缩进。第二，子类实现时**直接写同名方法就行，不需要任何标记**。

直接拿抽象类开刀会被当场拦下：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">abstract</span> <span style="color:#9b2393;font-weight:600">class</span> 动物
    <span style="color:#9b2393;font-weight:600">var</span> 名字 = <span style="color:#0a7d3f">""</span>
    <span style="color:#9b2393;font-weight:600">abstract</span> <span style="color:#9b2393;font-weight:600">def</span> 叫()
<span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#9b2393;font-weight:600">new</span> 动物()
<span style="color:#0b7285">print</span>(a)</code></pre>

```
第 4 行: 动物 是抽象类，不能 new；new 它的具体子类
第 5 行: 编译失败，不生成产物
```

**关于 `override`：5.17 没有这个词。** 语法条目表里留着 `override` 这一条，但真写进类体会报"class 体内未知语句 [ override ]"。子类重写父类方法就是直接写同名方法。

代价得自己承担：把 `叫` 打成 `h`，语言不会拦你——

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 动物
    <span style="color:#9b2393;font-weight:600">def</span> 叫()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"..."</span>
<span style="color:#9b2393;font-weight:600">class</span> 猫(动物)
    <span style="color:#9b2393;font-weight:600">def</span> h()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"喵"</span>
<span style="color:#9b2393;font-weight:600">var</span> m = <span style="color:#9b2393;font-weight:600">new</span> 猫()
<span style="color:#0b7285">print</span>(m.叫())</code></pre>

```
...
```

子类多了一个 `h`，父类的 `叫` 还在，调用时走到父类去，输出是 `...` 而不是 `喵`。这类 bug 能查一下午。有 `override` 的语言会在启动时就报"基类里没有同名方法"，Impor 现在不会，所以**改完方法名必须拿 `impor run` 跑一遍看输出**。

### 7.9 sealed：现在只能靠约定

`sealed` 的意思是"这个类不许再被继承"。字典里也留着这个词，但实测写出来是编译器当场把它当成一个未定义的名字：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">sealed</span> <span style="color:#9b2393;font-weight:600">class</span> FinalBox
    <span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">var</span> f = <span style="color:#9b2393;font-weight:600">new</span> FinalBox()
<span style="color:#0b7285">print</span>(f.n)</code></pre>

```
第1行: NameError: 名字未定义：sealed [E1008]
```

也就是说，5.17 里**没有任何强制手段**能阻止别人继承你的类。要表达"这个类不该被继承"，现在只有三条软办法：

1. 在类上面写一行注释，明确写"不要继承"；
2. 在文档里写清楚；
3. 把构造过程收进一个工厂函数，只暴露函数、不暴露类。

代价是真实的：拿 `match` 做穷尽判断时，语言不会帮你保证分支不漏——有人加了子类，你的 `match` 就静默漏掉一类。

它本来和 `abstract` 是一对反义词：`abstract` 说"我不完整，必须有人补完"，`sealed` 说"我已经完整，谁也别想再改"。现在只有前半句是真的。

### 7.10 可见性：现在全部公开

三个词写在字段或方法前面，本意是决定"从外面能不能碰"。但 5.17 的类体不认它们，一个都不认：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 账户
    <span style="color:#9b2393;font-weight:600">private</span> <span style="color:#9b2393;font-weight:600">var</span> 余额 = <span style="color:#b25000">0</span></code></pre>

```
第 2 行: class 体内未知语句 [ private ]
第 2 行: 编译失败，不生成产物
```

现在所有成员都是公开的，缩不住。能用的办法只有约定加设计：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 账户
    <span style="color:#9b2393;font-weight:600">var</span> 户名 = <span style="color:#0a7d3f">"公开"</span>
    <span style="color:#9b2393;font-weight:600">var</span> _余额 = <span style="color:#b25000">0</span>

    <span style="color:#9b2393;font-weight:600">def</span> 查()
        <span style="color:#9b2393;font-weight:600">return</span> self._余额

    <span style="color:#9b2393;font-weight:600">def</span> 存(钱)
        <span style="color:#9b2393;font-weight:600">if</span> 钱 &gt; <span style="color:#b25000">0</span>
            <span style="color:#9b2393;font-weight:600">set</span> self._余额 = self._余额 + 钱

<span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#9b2393;font-weight:600">new</span> 账户()
<span style="color:#9b2393;font-weight:600">set</span> a.户名 = <span style="color:#0a7d3f">"小满"</span>
a.存(<span style="color:#b25000">100</span>)
<span style="color:#0b7285">print</span>(a.户名, a.查())
<span style="color:#0b7285">print</span>(a._余额)</code></pre>

```
小满 100
100
```

最后一行是重点：`a._余额` 从外面照样读得到，**下划线只是给人看的，编译器不管**。这就是没有可见性关键字的真实代价。

三个要点：

1. **想"只能通过方法改"，靠约定。** `存()` 是唯一该走的口，但没人拦得住你直接 `set a._余额 = 9999`。
2. **方法里改字段必须写 `self.`。** 只写 `set _余额 = ...` 会报"变量 _余额 未声明"。
3. **文档要补位。** 没有 `private`，就得在字段旁写一句"内部账，别直接改"，让下划线加注释一起承担这个职责。


### 7.11 什么时候不用类

类不是万能答案。下面三种情况反而该避免用类：

数据只有字段没有行为，用 `struct` 或字典；只有一个函数的功能，用普通函数；需要跨文件共享的一组常量，用模块级 `const`。

过度使用类的典型症状是：每个类只有一个方法，方法体三行，构造函数五行的参数列表。这时候一个字典加一个纯函数就够了。

### 7.12 陷阱

一、忘记 `self`。`def 等级()` 里写 `分数 >= 90` 会报"变量未定义"，因为那是局部作用域。

二、`new` 不能省。`学生("小明")` 只是调用一个叫学生的函数，如果同名函数不存在就报未定义。

三、类体不能为空。

四、struct 不能有方法。

五、枚举打印是数字，要显示名字得自己写映射表或者用 `match`。

六、`interface` 里不能写字段，也不能 `new`。接口只声明方法签名。

七、`abstract def` 后面不能接函数体。写完签名就换行，别缩进。

八、覆盖父类方法忘写 `override`，拼错名字不会报错，只会静默多出一个新方法。

九、`sealed` 类和 `private` 成员越界，都在类型检查阶段报，不是运行时；`--strict-types` 只是把这类检查提前得更彻底，不是开关。

### 7.13 停下来，聊两句

**作者独白：** 我第一次写类，先把 `class 学生` 的壳敲出来准备一会儿再填，结果报错——类体不能是空的。当时觉得这限制很烦，后来想通了：一个没有任何内容的类，本来就不知道自己该是什么。

**问：** `struct` 和 `class` 到底怎么选？

**答：** 只看一条：要不要带行为。纯数据、跨语言传递、只要字段，用 `struct`；要方法、要状态变化，用 `class`。`struct` 里不能写方法，这一点没有例外。

**问：** 方法里为什么每个字段都要写 `self.`？

**答：** 因为 Impor 不做隐式解析。少写一个 `self.`，它不会猜你想指字段，而是当成一个未定义变量报错。

**问：** 继承要用吗？

**答：** 能用，但先别急着用。新手最常见的过度设计，就是为三个类画一棵继承树。组合往往更省事。

### 7.14 过关标准

1. 写一个 `银行账户` 类，有 `余额` 字段和 `存`、`取` 两个方法，取款超额时返回 `false` 不扣钱。
2. 写一个 `学生` 父类和一个 `体育生` 子类，子类重写"评分"方法，并在里面用 `super()` 复用父类结果。
3. 用 `enum` 表示一周七天，用 `match` 把数字转成中文名。
4. 用 `type` 写一个函数，参数不是 list 就返回空列表。
5. 写一个 `interface 可比较`（一个 `比(另一个)` 方法），让 `分数` 和 `年龄` 两个类都 `implements` 它。
6. 写一个 `abstract class 图形`，带 `abstract def 面积()`，再让 `圆` 和 `方` 各自 `override` 它；给两个具体类都加 `sealed`。
7. 给 `账户` 加上 `private var 余额` 和 `protected var 等级`，在类外面故意读一次，记住那条报错长什么样。


> **三分钟挑战 · 第 7 章**
> `sealed class 币` 之后再 `class 假币(币)`，会发生什么？先猜是运行时报错还是根本不跑。
> 答案和为什么在附录 G。


> **彩蛋 · 第 7 章**
> 全书写 `self` 的地方，原本写的都是 `this`。改了一整章。

这章做完了？去网页版判「第 7 章」那五道题——同一批题，判完盖章。

## 8 错误处理

> **事故速报 · 第 8 章**
> 他给一个 `try` 写了两个 `catch`，想让具体的异常接前面、兜底的接后面。
> 第二个 `catch` 让整个文件停在语法检查上，一行都没跑。

**前置**　第 7 章　｜　**约**　45 分钟　｜　**学完能**　用 `try` / `catch` / `finally` / `with` 写一段不会静默失败的代码


### 事件：写到一半的文件

小满写了个脚本，把全班名单整理成一张新表，写进文件，第二天贴出去。

名单是从别班要来的，格式不统一。有一行只有三个字段，模板要四个。

脚本跑到第 7 行数据时崩了。崩溃之前，它已经往输出文件里写了六行。

第二天贴出去的是半张表。六个人有成绩，剩下三十六个人连名字都没有。她第一反应是"数据丢了"，第二反应是"文件坏了"，最后一个才想到：程序是写到一半停的。

老周给的办法只有两条：写之前先验证，验证不过就别开始写。

"要么全写进去，要么一个字都不写。"他说，"半张表比没有表更糟，因为它看起来像真的。"

那天之后我们学会了三件事：文件不要边算边写、错误要带着行号抛出来、能处理的错误用返回值，不能处理的就让它炸得响亮一点。

新手写错误处理，通常经历三个阶段。

第一阶段，不写。程序一崩就重跑，反正数据小。第二阶段，什么都 try。整段代码包进 `try`，`catch` 里 `print("出错了")`，然后继续往下跑，错误被吞得干干净净，问题留到三天后爆发。第三阶段，开始问"这个错误我能不能当场处理"——能就用返回值，不能就抛出去，让调用者决定。

这一章的目标是让你直接跳到第三阶段。

### 8.1 声明异常类型

Impor 的异常必须先声明。异常类型用 `exception` 声明，抛出时带一条消息。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">exception</span> 余额不足

<span style="color:#9b2393;font-weight:600">def</span> 取钱(余额, 金额)
    <span style="color:#9b2393;font-weight:600">if</span> 金额 &gt; 余额
        <span style="color:#9b2393;font-weight:600">raise</span> 余额不足(<span style="color:#0a7d3f">"余额只有 "</span> + <span style="color:#0b7285">to_str</span>(余额))
    <span style="color:#9b2393;font-weight:600">return</span> 余额 - 金额

<span style="color:#0b7285">print</span>(取钱(<span style="color:#b25000">100</span>, <span style="color:#b25000">30</span>))</code></pre>

```
70
```

`raise` 只接受"异常类型 + 消息"这一种形式。实测 `raise "出错了"` 会被语法阶段拒绝（`E2002 期望ID`），因为解析器要的是一个异常类型名。所以临时抛错也要先声明一个 `exception`。

消息建议写成"人话 + 关键数据"，比如 `"余额只有 100"` 而不是 `"error"`。你三个月后看到这条报错时，会感谢现在的自己。

### 8.2 try / catch / finally

**打个比方：异常是火警。** `try` 是「可能有火的房间」，`catch` 是消防员，`finally` 是不管有没有火都要关掉的煤气。顺序永远是先处理火，再关煤气。

这个比方到哪儿会不准：火警只响一次，异常可以一层层往上抛，也可以被故意忽略（不推荐）；`finally` 哪怕在 `return` 之后也会执行。


`try` 里放可能出错的代码，`catch` 接住，`finally` 无论成败都执行。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">exception</span> 除零

<span style="color:#9b2393;font-weight:600">def</span> 安全除法(a, b)
    <span style="color:#9b2393;font-weight:600">if</span> b == <span style="color:#b25000">0</span>
        <span style="color:#9b2393;font-weight:600">raise</span> 除零(<span style="color:#0a7d3f">"除数不能为零"</span>)
    <span style="color:#9b2393;font-weight:600">return</span> a / b

<span style="color:#9b2393;font-weight:600">try</span>
    <span style="color:#0b7285">print</span>(安全除法(<span style="color:#b25000">10</span>, <span style="color:#b25000">2</span>))
    <span style="color:#0b7285">print</span>(安全除法(<span style="color:#b25000">10</span>, <span style="color:#b25000">0</span>))
<span style="color:#9b2393;font-weight:600">catch</span> 除零 e
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接住了："</span>, e.msg)
<span style="color:#9b2393;font-weight:600">finally</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"清理完成"</span>)</code></pre>

```
5.0
接住了： 除数不能为零
清理完成
```

注意 `安全除法(10, 2)` 先打印了 `5.0`，说明 `try` 块是"执行到出错为止"，前面的语句照常生效，出错的语句之后的语句不再执行。

`catch` 有两种写法：带类型 `catch 除零 e` 只接那一种异常，不带类型 `catch e` 接所有异常。**但一个 `try` 只能跟一个 `catch`**——实测写第二个 `catch`，解析器在第二个 `catch` 那一行直接报 `语法错误: 无法解析的记号 'catch' [E2002]`，退出码 2。这一点和 Python、Java 都不同，别照搬手感。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">exception</span> 甲
<span style="color:#9b2393;font-weight:600">exception</span> 乙

<span style="color:#9b2393;font-weight:600">try</span>
    <span style="color:#9b2393;font-weight:600">raise</span> 乙(<span style="color:#0a7d3f">"这是乙"</span>)
<span style="color:#9b2393;font-weight:600">catch</span> 乙 e
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接住乙："</span>, e.msg)</code></pre>

```
接住乙： 这是乙
```

带类型的 `catch` 是"只接这一种"：把上面改成 `catch 甲 e`，`乙` 就没人接了，异常继续往上抛，最后打印一条 `运行错误: 第4行: 乙: 这是乙 [E1099]`，退出码 1。这个行为是对的——写了 `catch 甲` 却把 `乙` 悄悄吞掉才是灾难。

所以需要按类型分情况处理时，只有一个 `catch` 可用，就在里面判断。注意 `type_of(e)` 只给 `obj`，拿不到你自己声明的异常名，能用的只有 `e.msg`——所以实践中靠给消息定一个前缀来区分（比如 `"除零: ..."`、`"网络: ..."`），或者干脆套两层 `try`，每层接一种。

> **小剧场 · 消防员只能派一个**
> 我：我写了两个 catch，具体的在前，兜底的在后。
> 阿哲：你这写法我在 Python 里天天用。
> 我：在这儿是语法错误，第二个 catch 直接把文件停住。
> 阿哲：那要分情况怎么办？
> 我：一个 catch 进去，自己看 `e.msg` 分。

同一个人、同一套习惯，换门语言就会撞墙。**这不是你笨，是语法结构不同**——而结构这件事，只能靠报错教你。

一个实测出来的坑：不要写**裸** `catch`（后面不带变量）。缩进块形式下，实测裸 `catch` 会静默吞掉异常且不执行块体，程序继续往下跑，看起来"什么都没发生"。这比报错更难查。结论：永远写 `catch e`，哪怕你不用 `e`。

一个实测出来的坑：不要写**裸** `catch`（后面不带变量）。缩进块形式下，实测裸 `catch` 会静默吞掉异常且不执行块体，程序继续往下跑，看起来"什么都没发生"。这比报错更难查。结论：永远写 `catch e`，哪怕你不用 `e`。

### 8.3 你只能拿到消息

异常对象上可以用的是 `e.msg`。有一部分旧文档写了 `e.cause`（原因链）和 `e.stack`（调用栈），但实测这两个属性在脚本层取不到，访问会报"对象无属性"。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">exception</span> 我的错

<span style="color:#9b2393;font-weight:600">try</span>
    <span style="color:#9b2393;font-weight:600">raise</span> 我的错(<span style="color:#0a7d3f">"出问题了"</span>)
<span style="color:#9b2393;font-weight:600">catch</span> e
    <span style="color:#0b7285">print</span>(e.msg)</code></pre>

```
出问题了
```

需要调用栈时，用运行时的报错输出本身：未捕获的异常会由 `impor_native.exe` 打印完整调用栈（`调用栈（自顶向下）` 那一段），这比在脚本里自己拼更全。想看更细的调试信息，加环境变量：

```
set IMPOR_DEBUG=1
impor run 程序.impor
```

### 8.4 assert 与 expect

`assert` 用于"这里必须成立，不成立就是代码有 bug"。它不处理外部输入的错误，只保护内部不变量。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 平均(列表)
    <span style="color:#9b2393;font-weight:600">assert</span> <span style="color:#0b7285">len</span>(列表) &gt; <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">var</span> 总 = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">for</span> x <span style="color:#9b2393;font-weight:600">in</span> 列表
        总 += x
    <span style="color:#9b2393;font-weight:600">return</span> 总 / <span style="color:#0b7285">len</span>(列表)

<span style="color:#0b7285">print</span>(平均([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>]))</code></pre>

```
2.0
```

`expect` 用于"我预期这个值等于某某"，失败时给出说明。它在 `impor test` 里最有用，第 13 章会讲。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">expect</span>(<span style="color:#b25000">2</span> + <span style="color:#b25000">2</span>, <span style="color:#b25000">4</span>, <span style="color:#0a7d3f">"二加二等于四"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"检查通过"</span>)</code></pre>

```
检查通过
```

`assert` 和 `expect` 的区别是使用场景：`assert` 保护函数内部的前提，`expect` 验证可观察的结果。前者是"我不信自己"，后者是"我不信这段逻辑"。

### 8.5 defer：没有这个词，用 try / finally

`defer` 的本意是把一个块登记为"离开函数时执行"，适合收尾：关文件、释放资源、打印统计。但 5.17 里没有这个语法——语法条目表里 `defer` 只被标成"预留，当前无语法"：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 处理()
    defer { <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"收尾"</span>) }
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"干活"</span>)</code></pre>

```
第 2 行: imporc 暂不支持 defer 清理块，本脚本请用 impor run / impor build / --py 跑
第 2 行: 编译失败，不生成产物
```

（这条提示又让你"用 impor run"，而你正在用的就是它；`--py` 在 5.17 也不存在了。）

替代写法是 `try` / `finally`：不管中间正常走完还是抛了 `raise`，`finally` 都执行。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 处理()
    <span style="color:#9b2393;font-weight:600">try</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第一步：干活"</span>)
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第二步：算账"</span>)
    <span style="color:#9b2393;font-weight:600">finally</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第三步：收尾"</span>)

处理()</code></pre>

```
第一步：干活
第二步：算账
第三步：收尾
```

和 `defer` 的差别有两处：**`finally` 只能有一个**，多件事要挤在同一块里按顺序写；它管的是"这个 try 块结束"，不是"整个函数结束"。所以想把三处收尾都挂在函数出口，只能在函数最外层套一个 `try` / `finally`。

### 8.6 with：一定会收尾的块

`defer` 没有，但 `with` **真的能用**。写法是 `with 表达式 as 名字`：进块时调用对象的 `__enter__`，出块时一定调用 `__exit__`——正常走完要调，中间 `return` 要调，块里抛异常也要调。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 文件袋
    <span style="color:#9b2393;font-weight:600">var</span> 名 = <span style="color:#0a7d3f">""</span>

    <span style="color:#9b2393;font-weight:600">def</span> __init__(名字)
        <span style="color:#9b2393;font-weight:600">set</span> self.名 = 名字

    <span style="color:#9b2393;font-weight:600">def</span> __enter__()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"打开 "</span> + self.名)
        <span style="color:#9b2393;font-weight:600">return</span> self

    <span style="color:#9b2393;font-weight:600">def</span> __exit__()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"关上 "</span> + self.名)

    <span style="color:#9b2393;font-weight:600">def</span> 写(内容)
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"写入 "</span> + 内容)

<span style="color:#9b2393;font-weight:600">with</span> <span style="color:#9b2393;font-weight:600">new</span> 文件袋(<span style="color:#0a7d3f">"作业.txt"</span>) <span style="color:#9b2393;font-weight:600">as</span> f
    f.写(<span style="color:#0a7d3f">"第一行"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"结束"</span>)</code></pre>

```
打开 作业.txt
写入 第一行
关上 作业.txt
结束
```

真正值钱的是出错那一次。下面这段在块里故意越界读表：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 门
    <span style="color:#9b2393;font-weight:600">def</span> close()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"关门"</span>)

<span style="color:#9b2393;font-weight:600">var</span> 表 = [<span style="color:#b25000">1</span>]
<span style="color:#9b2393;font-weight:600">try</span>
    <span style="color:#9b2393;font-weight:600">with</span> <span style="color:#9b2393;font-weight:600">new</span> 门() <span style="color:#9b2393;font-weight:600">as</span> g
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"进门"</span>)
        <span style="color:#0b7285">print</span>(表[<span style="color:#b25000">9</span>])
<span style="color:#9b2393;font-weight:600">catch</span> e
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接住"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"外面"</span>)</code></pre>

```
进门
关门
接住
外面
```

顺序值得念三遍：进门、关门、接住、外面。异常没有把收尾跳过去，也没有把程序带走——门先关上了，才轮到 `catch`。

两个实用细节。没有 `__enter__` / `__exit__` 的对象也能进 `with`，语言会退一步调用它的 `close()`，所以老代码里的资源类不用改。`as` 后面的名字拿到的是 `__enter__` 的返回值，不是表达式本身——想让块里拿到对象自己，就在 `__enter__` 里 `return self`。


### 8.7 用错误码定位问题

Impor 的错误码是分段的，记住段号比记具体编号有用：

| 段 | 含义 | 典型编号 |
|---|---|---|
| E1xxx | 运行时错误 | E1002 类型不匹配、E1005 值或转换、E1008 变量未定义、E1012 整数溢出、E1015 模块未找到、E1099 参数个数 |
| E2xxx | 语法与解析 | E2002 记号位置、E2007 语法未实现、E2099 保留关键字或非法结构 |

拿到错误码后，最有效的动作是：

```
impor explain E1008
```

它会打印成因、修复方法和示例。这比在网上搜"Impor 报错"有效得多，因为这门语言的资料里唯一权威的就是它自己的错误页。

### 8.8 什么时候用异常，什么时候用返回值

一条判断标准：**调用者能不能在当场处理。** 能处理（比如用户输入格式不对，提示重填）就用返回值；不能处理、必须中断当前流程（比如配置文件缺失、依赖不满足）就用异常。

用返回值时，约定要统一：成功返回结果，失败返回 `none`，或者返回 `{"ok": false, "错误": "..."}` 这样的结构。不要一会儿返回 `none`、一会儿返回 `-1`、一会儿又抛异常，三种混用会让调用者写三层判断。

### 8.9 陷阱

一、裸 `catch` 会静默吞异常，一律写 `catch e`。

二、`raise` 必须跟已声明的异常类型。

三、`e.cause`、`e.stack` 取不到，别照旧文档写。

四、`finally` 里不要 `return`，会盖掉异常，让 bug 消失得无影无踪。

五、异常不是控制流。用异常做"循环结束"或"条件跳转"，性能差而且难读。

### 8.10 停下来，聊两句

**作者独白：** 我写过一个只写 `catch` 不写变量的处理块。程序没崩，输出却全变成了 0，我花了很久怀疑数据源，最后发现异常被静默吞掉，循环继续跑，后面的值全是默认值。那是我第一次意识到："没报错"不等于"没出错"。

**问：** 那到底什么时候该 `try`？

**答：** 只在你真的能对这个错误做点什么的时候。处理不了就让它往上抛，让调用者决定。全都包起来，只会把问题推到更难查的地方。

**问：** 错误信息怎么取？

**答：** 只有 `e.msg` 在脚本层可用。`e.cause`、`e.stack` 取不到，别在代码里依赖它们。

**问：** 能 `raise "出错了"` 吗？

**答：** 不能，必须抛异常类型。先把类型定义出来，再抛它。

### 8.11 过关标准

1. 声明两个异常类型，写一个函数按条件抛出不同的那个，在调用处分别接住。
2. 用 `try/catch/finally` 写"读文件、解析、无论成败都打印统计"的流程。
3. 解释 `assert` 和 `expect` 的使用场景差异。
4. 用 `try` / `finally`（或 `with`）写一个函数，保证"开始/结束"成对打印。


> **三分钟挑战 · 第 8 章**
> 写 `catch 甲 e` 去接一个 `乙`，会打印什么？退出码又是几？
> 答案和为什么在附录 G。


> **★ 彩蛋 · 第 8 章**
> 你要是写了两个 `catch`，别怀疑自己——是它只准一个。

这章做完了？去网页版判「第 8 章」那五道题——同一批题，判完盖章。

## 9 模块与项目

> **事故速报 · 第 9 章**
> 他给模块文件写了 `export`，直接运行时被拒：「export 只能在模块文件中使用」。
> 同一个文件，被 `import` 的时候却好好的。他开始怀疑「文件」是不是也分场合。

**前置**　第 8 章　｜　**约**　40 分钟　｜　**学完能**　把两个文件拆成模块跑通，知道 `export` 单独 run 会报什么


### 事件：三个文件互相不认识

小满把两百行的成绩脚本拆成了三个文件：一个读数据，一个算分，一个输出。

拆完，一行都跑不起来。

先是"变量未定义"，她把 `use` 加在文件头，好了。接着另一个文件也报"未定义"，她又加了一遍。第三个文件里出现了 `表.read`，报错，她照着 Python 的记忆写的——以为 `use` 之后会有一个叫 `表` 的模块对象在那里等她。

并没有。

"它只把名字倒进来，没给你造一个盒子。"老周说，"你要盒子，用 `import 名 as 别名`。"

阿哲在旁边试着跑，问了一句让三个人都停下来想的话："那我怎么知道它到底倒进来了哪些名字？"

那天我们把三个文件里的名字全部列了一遍，才发现真正需要共享的只有四个。剩下十几个是因为"顺手写在一起"，谁都不知道谁在用。

拆文件的真正成本不是拆，是**决定哪些名字该被看见**。这一章讲这件事。

模块这一章有一节看着最枯燥，其实是全书性价比最高的——`use` 和 `import` 的区别。

它枯燥是因为在讲命名空间；它值钱是因为，你将来遇到的第一个"明明导入了却说未定义"，多半就是这里错了。花五分钟把那张表看懂，能省掉很多次"我明明写了啊"。

### 9.1 三种导入写法，区别是硬的

**打个比方：模块是工具箱。** `use` 是把工具全倒在桌上，直接拿名字用；`import 名 as 别名` 是整箱搬进来，要用时写「箱子.工具」；`from 名 import 工具` 是只抽出那一把螺丝刀。

这个比方到哪儿会不准：工具箱里的东西是共享的，改一处会影响所有用它的人；`use` 倒出来的名字还可能和你自己的名字撞车。


这是初学者最容易混的一节，直接给结论表，全部实测。

| 写法 | 你拿到什么 | 怎么用 | 适合 |
|---|---|---|---|
| `import 模块` | 模块对象 | `模块.函数()` | 想保留命名空间 |
| `import std.fs as fs` | 模块对象（别名） | `fs.read()` | 名字太长或要避免重名 |
| `from 模块 import 名字 as 别名` | 只拿到那几个名字 | 直接 `函数()` | 只用一个函数 |
| `use std.fs` | 把模块的导出名**倒进当前作用域** | 直接 `read()` | 短脚本、图省事 |

`use` 和 `import` 的差异必须亲手体验一次，否则一定会踩坑：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.fs

<span style="color:#0b7285">filewrite</span>(<span style="color:#0a7d3f">"测试.txt"</span>, <span style="color:#0a7d3f">"内容"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">fileread</span>(<span style="color:#0a7d3f">"测试.txt"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">fileexists</span>(<span style="color:#0a7d3f">"测试.txt"</span>))</code></pre>

```
内容
True
```

这段能跑。但如果你写成 `use std.fs` 之后又调 `fs.read(...)`，会得到"变量 fs 未定义"：`use` 只倒名字，不创建 `fs` 这个模块对象。想用 `fs.` 前缀就必须 `import std.fs as fs`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> std.fs <span style="color:#9b2393;font-weight:600">as</span> fs

fs.write_text(<span style="color:#0a7d3f">"测试2.txt"</span>, <span style="color:#0a7d3f">"内容"</span>)
<span style="color:#0b7285">print</span>(fs.read(<span style="color:#0a7d3f">"测试2.txt"</span>))
<span style="color:#0b7285">print</span>(fs.exists(<span style="color:#0a7d3f">"测试2.txt"</span>))</code></pre>

```
内容
True
```

两个选择的建议：脚本超过一百行，一律用 `import ... as`，因为半年后你看到 `read(...)` 会想不起它是读文件还是读数据库；十行的临时脚本，用 `use` 省事。

### 9.2 自己写模块

一个 `.impor` 文件就是一个模块。默认情况下模块里的名字对外不可见，要暴露必须写 `export`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：工具.impor</span>
<span style="color:#8a949e;font-style:italic">## 打招呼</span>
<span style="color:#9b2393;font-weight:600">def</span> 打招呼(名)
    <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"你好，"</span> + 名

<span style="color:#9b2393;font-weight:600">def</span> 私有辅助(x)
    <span style="color:#9b2393;font-weight:600">return</span> x

<span style="color:#9b2393;font-weight:600">export</span> 打招呼</code></pre>

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：主程序.impor</span>
<span style="color:#9b2393;font-weight:600">import</span> 工具
<span style="color:#0b7285">print</span>(工具.打招呼(<span style="color:#0a7d3f">"小明"</span>))</code></pre>

```
你好，小明
```

`私有辅助` 没有 `export`，所以外部调它拿不到，这就是最小的封装。模块名就是文件名去掉 `.impor`，可以用中文（`import 工具` 实测通），但路径里别放空格。

**不过这里有一个和 2.4 插值同源的缺口，绕不过去，先记下来。** 5.17 的原生后端上，**模块名可以是中文，成员名不能是中文**：`工具.打招呼("小明")` 会报 `AttributeError: 模块没有属性 打招呼 [E1006]`，可同一个文件里换成 `工具.greet("小明")` 就能跑。三个隔离实测：

| 模块名 | 成员名 | 结果 |
|---|---|---|
| 中文 `工具A` | ASCII `greet` | 通 |
| ASCII `libB` | 中文 `打招呼` | `E1006 模块没有属性` |
| 中文 `工具` | 中文 `打招呼` | `E1006 模块没有属性` |

所以定死一条临时纪律：**文件名随便中文，导出的函数名用 ASCII。** 上面那段示例里的 `打招呼` 现在就属于"看着对、跑不通"的写法，等你试的时候把成员名改成 `hello` 之类的 ASCII 名即可。根因是成员查表只认 ASCII 标识符，与插值那条是同一处；修好之后这条纪律作废。

**这里有一条必须记住的纪律：同一个模块，只准用一种导入方式。** 如果在同一个文件里既写 `import 工具` 又写 `from 工具 import 打招呼`，会得到：

```
out2.c:9380: error: 'g_imx____打招呼' undeclared
第 13 行: C 编译失败，未生成产物
```

`g_imx____打招呼` 这个畸形名字（中间是四个下划线）说明两套绑定各生成了一个符号，撞在一起。看到 `g_imx_` 前缀的 undeclared，先查"我是不是对同一个模块用了两种导入"。

想换短名，就从一开始只用 `from`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：主程序2.impor</span>
<span style="color:#9b2393;font-weight:600">from</span> 工具 <span style="color:#9b2393;font-weight:600">import</span> 打招呼 <span style="color:#9b2393;font-weight:600">as</span> hi
<span style="color:#0b7285">print</span>(hi(<span style="color:#0a7d3f">"小红"</span>))</code></pre>

```
你好，小红
```

### 9.3 namespace：没实现，用前缀凑

不是所有东西都值得拆成文件。五个常量加三个小函数，塞进三个 `.impor` 反而更难读。这时候本该用 `namespace` 在同一个文件里开个小房间，但 5.17 没有：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">namespace</span> 数学
    <span style="color:#9b2393;font-weight:600">var</span> pi = <span style="color:#b25000">3.14159</span></code></pre>

```
第1行: NameError: 名字未定义：namespace [E1008]
```

带冒号也不行，第 1 行报 `无法识别的语句 [ : ]`。`impor build` 会直接拦下来：

```
impor: build（C 后端，语法子集）不支持：namespace 命名空间（原生后端暂不支持；请用 impor run 运行，或把它拆成独立模块文件）（第 1 行第 1 列）。
```

拒绝得干净，不会偷偷算错——这比"看着能用、结果错"好得多。

替代办法是**前缀命名**，把分组信息写进名字：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">const</span> 数学_pi = <span style="color:#b25000">3.14159</span>

<span style="color:#9b2393;font-weight:600">def</span> 数学_双倍(x)
    <span style="color:#9b2393;font-weight:600">return</span> x * <span style="color:#b25000">2</span>

<span style="color:#0b7285">print</span>(数学_pi)
<span style="color:#0b7285">print</span>(数学_双倍(<span style="color:#b25000">21</span>))</code></pre>

```
3.14159
42
```

它不好看，但一眼看得出归属，全局搜索也搜得到。等 `namespace` 落地再换回来时，只需要改名，逻辑一行不用动。

### 9.4 目录包：结构认，成员调不到

一个目录里有 `__pkg__.impor`，这个目录就成了一个包，`import 目录名` 本该拿到 `__pkg__.impor` 导出的东西。

```
项目/
  主程序.impor
  数学/
    __pkg__.impor
```

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 数学/__pkg__.impor</span>
<span style="color:#9b2393;font-weight:600">def</span> 平方(x)
    <span style="color:#9b2393;font-weight:600">return</span> x * x

<span style="color:#9b2393;font-weight:600">export</span> 平方</code></pre>

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 主程序.impor</span>
<span style="color:#9b2393;font-weight:600">import</span> 数学
<span style="color:#0b7285">print</span>(数学.平方(<span style="color:#b25000">6</span>))</code></pre>

**结构是认的，但成员调不到**：

```
运行错误: 第0行: RuntimeError: C 后端不认识这个内建函数 "平方"（1 个实参） [E1099]
```

这和第 42 章那条规律是同一个坑：**包里的纯 Impor 函数，C 后端拿不到实现**。想现在就把代码分目录，只能把包里的内容挪成同目录下的单文件模块（第 9.2 节那种），或者干脆一个文件写到底。等这条修好，再按"一个目录一个主题"来组织。

### 9.5 项目骨架

超过三个文件就该有项目结构。`impor pkg init` 会生成一个带 `impor.toml` 的骨架，`impor new 文件名.impor` 会生成一个最小脚本模板。

```
impor new 脚本.impor
```

生成的模板内容：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// Impor (I++) 脚本</span>
<span style="color:#9b2393;font-weight:600">var</span> name = <span style="color:#0a7d3f">"世界"</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好,"</span>, name)</code></pre>

`impor.toml` 是这个项目的身份证，主要装三类信息：项目名和版本、模块搜索路径、lint 配置。一个典型的最小配置：

```toml
[package]
name = "成绩工具"
version = "0.1.0"

[registry]
url = "https://registry.example.com/impor"
token_env = "IMPOR_TOKEN"
```

`[registry]` 段只有在你用私有包源时才需要，个人项目留空即可。

### 9.6 包管理器

Impor 有一套完整的包管理命令，能力与主流的同级别工具对齐：

| 命令 | 作用 |
|---|---|
| `impor pkg install ./路径` | 装本地源码包 |
| `impor pkg install git+https://...` | 从 git 装 |
| `impor pkg install --frozen` | 按 lock 文件精确还原（CI 用） |
| `impor pkg list` | 看依赖 |
| `impor pkg lock` | 生成锁文件 |
| `impor pkg check` | 校验锁文件与缓存一致 |
| `impor pkg upgrade` | 升级 |
| `impor pkg pack ./库 -o dist` | 确定性打包 |
| `impor pkg publish ./库` | 发布到私有源 |
| `impor pkg remove 名字` | 卸载 |

装好的包进平台缓存目录（Windows 是 `~/.impor/pkg`），运行时自动加入模块搜索路径，所以 `import 包名` 直接可用，不需要改配置。

对个人项目来说，真正会用到的是 `lock` 和 `install --frozen`：把 `impor.lock` 提交进仓库，别人用 `--frozen` 能装出逐字节一致的依赖。没有这一步，"在我机器上是好的"就永远无法反驳。

### 9.7 一个三文件项目的正确结构

```
成绩工具/
  主程序.impor          入口，只负责读参数和分派
  成绩/
    __pkg__.impor       对外导出的函数
    解析.impor          内部实现
    报告.impor          内部实现
  data/
    成绩.csv
  测试/
    测试解析.impor
  impor.toml
```

分工原则：入口薄，逻辑在包里，数据在 data，验证在测试。入口文件里不应该出现业务计算，这样换一个命令行界面（比如加个图形界面）时，业务代码一行都不用改。

### 9.8 陷阱

一、`use` 不创建模块对象，别写 `use std.fs` 又想 `fs.read`。

二、模块名冲突。两个模块都导出 `sort`，`use` 进来之后就分不清了，这时候必须用 `import ... as`。

三、循环导入。A 导 B、B 导 A，运行时会得到"模块未找到"或半初始化的模块，`impor check-imports` 能提前查出来。

四、忘记 `export`，然后在主程序里得到"没有这个成员"。这是最高频的模块错误，没有之一。

### 9.9 停下来，聊两句

**作者独白：** 我 `use` 了一个文件模块，然后很自然地写了 `fs.read(...)`，报未定义。查了半天才发现 `use` 只是把名字倒进来，根本没造一个模块对象。Python 带来的直觉，在这里是负资产。

**问：** 我的程序才两百行，需要拆模块吗？

**答：** 暂时不用。分文件的收益是"能各自独立修改"，两百行还轮不到这个需求。等到你要找某个函数需要滚三屏的时候，再拆。

**问：** 为什么导入会找不到模块？

**答：** 先跑 `impor check-imports 文件.impor`，它会逐条把 `import` 指的路径对着磁盘核一遍。很多"找不到"其实是路径不对，或者用了便携版运行时找不到 `std`。

**问：** 包的入口文件为什么叫 `__pkg__.impor`？

**答：** 那是这个语言的约定，不是可选项。改别的名字，导入就会失败。

### 9.10 过关标准

1. 用 `import ... as` 和 `use` 各写一次 std.fs 的调用，说出两者的差别。
2. 把第 6 章的"及格名单"函数抽成独立模块并导出，在主程序里调用。
3. 建一个目录包，`__pkg__.impor` 里导出两个函数、隐藏一个，验证外部拿不到隐藏的那个。
4. 说出 `impor.lock` 的作用，以及为什么 CI 要用 `--frozen`。

### 彩蛋三｜四个线程，慢了一秒

一个任务要读四十个文件、把它们加起来。单线程约十二秒，四个线程约十三秒。

问题：机器明明有八个核，另外几个核在干什么？如果让四个线程各读各的、最后再加一次，会更快吗？为什么？

提示：第 12 章的"等待重叠"。答案见附录 G。

> **三分钟挑战 · 第 9 章**
> 把 `工具.impor` 直接 `run` 一次，再让 `主程序.impor` 去 `import` 它。两次结果一样吗？
> 答案和为什么在附录 G。


> **彩蛋 · 第 9 章**
> `impor.toml` 这个名字，在书里出现过 30 次以上，但一次都没让你手写过。

这章做完了？去网页版判「第 9 章」那五道题——同一批题，判完盖章。



## 第四部分 进阶

这一部分的四章，共同点是"你迟早会需要，但第一次看到会觉得用不上"。

标准库、文件、并发、工具链——听着都像"以后再说"的东西。现实是：你写第一个真项目时，四样全要。要读别人的数据（文件），要按官方格式输出（标准库），要等网络或算大数（并发），要在出错时不靠瞎猜（工具链）。

一句实话放在开头：这一部分不用通读。先把第 11 章的文件读写和 JSON 学会，剩下的当字典，需要时翻。教程的价值不在于你从头背到尾，而在于你需要的时候找得到。

## 10 标准库全景

> **事故速报 · 第 10 章**
> 他找了半小时 `random.choice`，文档、搜索、旧笔记全翻过。
> 最后发现：`use std.random` 之后要裸调 `choice`，加上 `random.` 前缀反而报 `E1008`。

**前置**　第 9 章　｜　**约**　35 分钟　｜　**学完能**　记住 51 个模块里最该翻的那三个，遇到问题知道先去哪儿找


### 事件：我手写了一遍四件套

阿哲要统计一份聊天记录里每个人说了多少句话。

他写了四段代码：去重的、把每句话映射成名字的、过滤掉空行的、累加的。写完两小时，还挺得意，说这叫"自己实现，理解得深"。

小满看了一眼，问："你导过 `std.collections` 吗？"

没有。

那四个东西在那儿躺着，一个下午白干。

阿哲当时的表情我记不清了，但他后来说的一句话很有用："自己实现一遍是对的，但是要在你知道有现成的时候之后。"

老周补了半句："知道有现成，还要知道它比你的好在哪。它不是比你聪明，是它被更多人踩过。"

这一章就是那张"现成清单"。五十一个模块，不用背，但要知道每一类需求大概归到哪一格。

五十一个模块，听起来像要背很久。

这个数字做过一次对账：`impor/std` 下实有 52 个 `.impor` 文件，扣掉包入口 `__pkg__`，是 51 个真模块。5.17.0 的书写的是四十九个，少算了后加的 `store` 和 `vlist`——旧版里的数字别当真，以目录为准。

好消息是不用背。这张全景表的正确用法是"遇到某类任务时，回来查一眼有没有现成的"。绝大多数人长期只用其中十来个，剩下的知道存在就行。

### 10.1 五十一个模块怎么记

标准库不需要背，需要的是"遇到一件事时知道去哪个模块找"。按用途分六组，记住组就够了。

| 分组 | 模块 | 用途 |
|---|---|---|
| 文本与数据 | text、nstr、collections、ncollections、json、csv、table、regex、encoding、bytes、template、diff | 字符串处理、容器算法、序列化、表格、正则、编码 |
| 数学与统计 | mathx、stats、random、units、color、image | 数论与数值、统计量、随机、单位换算、颜色、图像 |
| 算法 | sort、algo | 排序、查找、极值下标 |
| 文件与系统 | fs、nfs、path、process、mem、store | 读写文件、路径处理、子进程、内存、JSON 文件当薄表用 |
| 时间与并发 | time、thread、channel、sync、pool、atomic、ipc | 计时、线程、通道、锁、线程池、原子量、进程间通信 |
| 网络与服务 | socket、http、httpd、httpdbin、netbin、browser | 套接字、HTTP 客户端与服务端、浏览器驱动 |
| 工程支撑 | log、config、cli、test、bench、metrics、cache、uuid、semver、validate、ui、vlist | 日志、配置、命令行解析、测试、基准、指标、缓存、标识、版本号、校验、界面、长列表切片 |

`n` 开头的几个（nstr、ncollections、nfs、httpdbin、netbin）是"原生/二进制"版本，走的是更底层的路径，日常用不到，等你做到高性能 I/O 时再回来看。

记住三个入口，能解决 80% 的查库问题：`impor doc 名字` 在 188 篇官方文档里搜写法，`impor check-imports 文件.impor` 核对模块路径通不通，模块文件开头的注释和 `def` 列表就是接口文档。
（旧版那个 语法条目 `名字` 属于 CPython 工具链，原生 CLI 已经没有了；它背后的语法条目数据还留在 `runtime/impor/syntax_ref.py`，用记事本打开就能查——书里后面提到"语法条目"，指的都是这份表。）

### 10.2 std.text：字符串的延伸

内建函数管单点操作，`std.text` 管组合操作。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.text

<span style="color:#0b7285">print</span>(split(<span style="color:#0a7d3f">"a,b,c"</span>, <span style="color:#0a7d3f">","</span>))
<span style="color:#0b7285">print</span>(join([<span style="color:#0a7d3f">"a"</span>, <span style="color:#0a7d3f">"b"</span>], <span style="color:#0a7d3f">"+"</span>))
<span style="color:#0b7285">print</span>(repeat_str(<span style="color:#0a7d3f">"ab"</span>, <span style="color:#b25000">2</span>))
<span style="color:#0b7285">print</span>(pad_left(<span style="color:#0a7d3f">"7"</span>, <span style="color:#b25000">3</span>, <span style="color:#0a7d3f">"0"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">trim</span>(<span style="color:#0a7d3f">"  x  "</span>))</code></pre>

```
['a', 'b', 'c']
a+b
abab
007
x
```

`pad_left` 是排版的刚需：编号对齐、金额对齐、生成定宽表格。它和 `strpad` 是同一族，一个偏左一个偏右，用的时候查一下参数顺序。

### 10.3 std.mathx：数学工具箱

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.mathx

<span style="color:#0b7285">print</span>(gcd(<span style="color:#b25000">12</span>, <span style="color:#b25000">18</span>), is_prime(<span style="color:#b25000">7</span>), is_prime(<span style="color:#b25000">9</span>), fact(<span style="color:#b25000">5</span>), avg([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>]))</code></pre>

```
6 True False 120 2.0
```

`avg` 返回浮点，这是它和"自己求和再除"的唯一区别：它替你把除法写对了。做成绩统计时，`avg` 的结果记得 `round` 再打印，否则会得到一长串小数。

### 10.4 std.collections：函数式四件套

`map`、`filter`、`uniq`、`reduce`，四个函数覆盖了绝大多数"对列表做点什么"的需求。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.collections

<span style="color:#0b7285">print</span>(<span style="color:#0b7285">map</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>], lambda x: x * <span style="color:#b25000">10</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">filter</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>], lambda x: x &gt; <span style="color:#b25000">2</span>))
<span style="color:#0b7285">print</span>(uniq([<span style="color:#b25000">1</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">3</span>]))
<span style="color:#0b7285">print</span>(reduce([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>], lambda (a, b): a + b, <span style="color:#b25000">0</span>))</code></pre>

```
[10, 20, 30]
[3, 4]
[1, 2, 3]
10
```

`reduce` 的第三个参数是初始值，必须给，否则空列表无法归约。`lambda (a, b)` 的括号别忘了，这是第 5 章强调过的规则。

这四个函数都返回新列表，不改入参，所以可以安全地串起来用管道：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.collections

<span style="color:#0b7285">print</span>([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">5</span>, <span style="color:#b25000">6</span>] |&gt; uniq |&gt; <span style="color:#0b7285">len</span>)</code></pre>

```
6
```

### 10.5 排序与查找

`std.sort` 提供 `sort`（升序）和 `sort_by`（自定义顺序），`std.algo` 提供 `sorted` / `sorted_desc` / `bsearch` / `index_of`。两套都用 `use` 倒进当前作用域。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.sort
<span style="color:#9b2393;font-weight:600">use</span> std.algo

<span style="color:#0b7285">print</span>(sort([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]))
<span style="color:#0b7285">print</span>(sorted([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]), sorted_desc([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]))
<span style="color:#0b7285">print</span>(bsearch([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>], <span style="color:#b25000">2</span>), index_of([<span style="color:#b25000">5</span>, <span style="color:#b25000">6</span>], <span style="color:#b25000">6</span>))</code></pre>

```
[1, 2, 3]
[1, 2, 3] [3, 2, 1]
1 1
```

`bsearch` 只对已排序的列表有效，返回下标，找不到返回 -1。对未排序的列表用它不会报错，只会给你一个错误答案，这是二分查找的经典坑。

`sort` 只接受一个参数，想自定义顺序必须用 `sort_by`，第二个参数回答"a 该不该排在 b 前面"：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.sort
<span style="color:#0b7285">print</span>(sort_by([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>], lambda (a, b): a &gt; b))
<span style="color:#0b7285">print</span>(sort_by([<span style="color:#b25000">3</span>, <span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>], lambda (a, b): a &lt; b))</code></pre>

```
[3, 2, 1]
[1, 2, 3]
```

**但 `sort_by` 对字符串列表是坏的**，实测：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.sort
<span style="color:#0b7285">print</span>(sort_by([<span style="color:#0a7d3f">"aaa"</span>, <span style="color:#0a7d3f">"b"</span>, <span style="color:#0a7d3f">"cc"</span>], lambda (a, b): <span style="color:#0b7285">len</span>(a) &lt; <span style="color:#0b7285">len</span>(b)))</code></pre>

输出是两串乱码加一个 `'aaa'`（形如 `['<乱码>', '<乱码>', 'aaa']`，每次的乱码字节可能不同，所以这里不贴具体字符）。排序过程把字符串内容破坏了——**不报错，输出还"看着像个列表"**，这比崩溃更难发现。

**所以 `sort_by` 现在只对数字列表可信**。要按长度排字符串，自己写：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 按长排(表)
    <span style="color:#9b2393;font-weight:600">var</span> 结果 = []
    <span style="color:#9b2393;font-weight:600">for</span> x <span style="color:#9b2393;font-weight:600">in</span> 表
        <span style="color:#9b2393;font-weight:600">var</span> 位 = <span style="color:#0b7285">len</span>(结果)
        <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(结果))
            <span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">len</span>(x) &lt; <span style="color:#0b7285">len</span>(结果[i])
                <span style="color:#9b2393;font-weight:600">set</span> 位 = i
                <span style="color:#9b2393;font-weight:600">break</span>
        <span style="color:#9b2393;font-weight:600">set</span> 结果 = <span style="color:#0b7285">arrinsert</span>(结果, 位, x)
    <span style="color:#9b2393;font-weight:600">return</span> 结果

<span style="color:#0b7285">print</span>(按长排([<span style="color:#0a7d3f">"aaa"</span>, <span style="color:#0a7d3f">"b"</span>, <span style="color:#0a7d3f">"cc"</span>]))</code></pre>

```
['b', 'cc', 'aaa']
```

内建的 `arrsort` 只做升序，而且**原地改、不返回新列表**（第 6.1 节那张表的例外项）：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 表 = []
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">2000</span>)
    <span style="color:#0b7285">arrappend</span>(表, <span style="color:#b25000">2000</span> - i)
<span style="color:#0b7285">arrsort</span>(表)
<span style="color:#0b7285">print</span>(表[<span style="color:#b25000">0</span>], 表[<span style="color:#0b7285">len</span>(表) - <span style="color:#b25000">1</span>])</code></pre>

```
1 2000
```

注意别写 `var 有序 = arrsort(表)`——那样 `有序` 是 `None`。

性能上，`arrsort` 走 C 实现，几千条瞬间完成；自己写的插入排序是 O(n²)，上千条就开始肉眼看得出慢。所以默认用 `arrsort`，要别的顺序再考虑 `sort_by`（数字）或手写。

### 10.6 统计与随机

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.stats
<span style="color:#9b2393;font-weight:600">use</span> std.random

<span style="color:#0b7285">print</span>(mean([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>]), median([<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>, <span style="color:#b25000">4</span>]), stddev([<span style="color:#b25000">2</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">4</span>, <span style="color:#b25000">5</span>, <span style="color:#b25000">5</span>, <span style="color:#b25000">7</span>, <span style="color:#b25000">9</span>]))

<span style="color:#0b7285">seed</span>(<span style="color:#b25000">42</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">randi</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">100</span>), <span style="color:#0b7285">randstr</span>(<span style="color:#b25000">6</span>))</code></pre>

```
2.0 2.5 2.0
76 CnWzTs
```

`median` 对偶数个元素取中间两个的平均，所以 `[1, 2, 3, 4]` 得到 2.5。`stddev` 是标准差，衡量"数据离平均值有多散"，做成绩分析时比平均分更有信息量。

`seed` 让随机可复现：同一个种子得到同一串随机数。实测 `seed(42)` 之后 `randi(1, 100)` 连续两次都是 76，连 `randstr(6)` 都固定成 `CnWzTs`——**种子里连字符串的随机也被锁住了**。测试里必须用 `seed`，否则每次跑出来的数字都不一样，断言永远过不了。

### 10.7 停下来，聊两句

**作者独白：** 我手写过一次 CSV 解析，`split(",")` 加循环，写完还挺得意。三天后数据里出现一个带逗号的地址，整个表格错位。后来翻标准库，发现它本来就在那儿，我花了半天重新发明了一个更差的。

**问：** 五十一个模块要背下来吗？

**答：** 背不下来，也不用背。你需要建立的是"这个需求大概归哪一类"的直觉，具体名字去 `list-modules` 查。

**问：** 为什么 `use std.mathx` 会报找不到模块？

**答：** 多半是 `runtime` 联接指错了目录。旧资料里“换一个入口试试”的办法已经失效——`python Impor.py` 下架了，现在只有 `impor` 一条路。先跑 `impor doctor` 看它把 `runtime` 解到了哪里，再 `mklink /J` 修。

**问：** 标准库函数和手写，选哪个？

**答：** 标准库，除非它确实不满足需求。你手写的版本不会有别人帮你测过边界情况。

### 10.8 过关标准

1. 用 `map` + `filter` 把 `[1,2,3,4,5,6]` 变成"偶数的平方"列表。
2. 用 `sort_by` 把一组学生按分数从高到低排，分数相同按姓名排。
3. 说出 `std.sort` 的复杂度，以及什么时候不该用它。
4. 用 `seed` 写一个可复现的"抽奖"程序，跑两次结果一致。


> **三分钟挑战 · 第 10 章**
> `std` 下到底有多少个模块？别信目录数，数 `.impor` 文件再想想 `__pkg__`。
> 答案和为什么在附录 G。


> **彩蛋 · 第 10 章**
> `std.text` 里那个把字符串变大的函数叫 `upper`，不是 `toupper`，也不是 `upperCase`。

这章做完了？去网页版判「第 10 章」那五道题——同一批题，判完盖章。

## 11 文件、文本与数据

> **事故速报 · 第 11 章**
> 他的正则 `\d{3}` 对着串里明明白白的三位数字，返回 `False`。
> 他把那串数字复制出来数了三遍，第三遍开始怀疑自己的眼睛。

**前置**　第 10 章　｜　**约**　45 分钟　｜　**学完能**　读写文件、处理一份 CSV，并且留意 Windows 上那两个换行字节


### 事件：名字里有个逗号

名单里有个人叫"李,雷"——家长在名字里用了逗号，很罕见，但确实存在。

小满的脚本用 `split(",")` 拆每一行。这一行拆出来 5 个字段，模板只有 4 个。

后面所有字段整体错位：原本的班级变成了学号，原本的分数变成了班级。

程序没报错。它虔诚地把错位的数据写进了新表，还排好了序。

第二天班主任拿着这张表问："这个人的分数怎么是班级号？"

小满后来说了一句很像老周的话：**"我不该猜格式，我该问格式。"**

真正解决这件事的是一行导入：CSV 模块自己处理引号、逗号和换行，不用你猜。她原来那二十行手写解析，全删了。

这一章讲文件、CSV、JSON、正则。核心就一句：数据是别人给的，格式是他们定的，你只能照单收下。

程序一旦碰文件，就从不听话变成危险了——数据库能被写坏，作业能被覆盖，日志能被清空。

所以这一章有两层：第一层是"怎么读写"，第二层是"怎么读写不出事"。第二层比第一层重要，因为第一层的错误会报错，第二层的错误会静默地毁掉数据。

### 11.1 两套文件 API

Impor 有两套读写文件的方式，一套是内建函数，一套是 `std.fs` 模块。内建的够用，模块的更完整。

| 需求 | 内建写法 | std.fs 写法 |
|---|---|---|
| 整个读 | `fileread(路径)` | `fs.read(路径)` |
| 整个写 | `filewrite(路径, 内容)` | `fs.write_text(路径, 内容)` |
| 追加一行 | `writeln(路径, 行)` | 无直接对应 |
| 按行读 | `filelines(路径)` | 无直接对应 |
| 是否存在 | `fileexists(路径)` | `fs.exists(路径)` |
| 大小 | `filesize(路径)` | `fs.size(路径)` |
| 列目录 | `filelist(路径)` | `fs.list(路径)` |
| 建目录 | `filemkdir(路径)` | `fs.mkdir(路径)` |
| 移动 | `filemv(旧, 新)` | `fs.move(旧, 新)` |

`filelines` 是最常用的一个，它把文件按行切成列表，省掉你自己 split 的麻烦：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">filewrite</span>(<span style="color:#0a7d3f">"清单.txt"</span>, <span style="color:#0a7d3f">"买牛奶\n写作业\n背单词\n"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 行 = <span style="color:#0b7285">filelines</span>(<span style="color:#0a7d3f">"清单.txt"</span>)
<span style="color:#0b7285">print</span>(行)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"共"</span>, <span style="color:#0b7285">len</span>(行), <span style="color:#0a7d3f">"行"</span>)</code></pre>

```
['买牛奶', '写作业', '背单词']
共 3 行
```

注意写入的字符串末尾有换行，读出来只有三项，说明 `filelines` 自动处理了行尾，不会给你一个空字符串项。

一个实测的细节：写文件时 `\n` 在 Windows 上会落成 `\r\n`（回车加换行），所以"第一行\n第二行\n"共 20 个字符，文件大小是 22 字节。这不影响 Impor 自己读写，但把文件交给别的程序时要留意换行格式。

文件不存在时 `fileread` 会报错，不会返回空字符串。所以"读之前先判断"是必须的：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 路径 = <span style="color:#0a7d3f">"配置.txt"</span>
<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">fileexists</span>(路径)
    <span style="color:#0b7285">print</span>(<span style="color:#0b7285">fileread</span>(路径))
<span style="color:#9b2393;font-weight:600">else</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"配置文件不存在，使用默认设置"</span>)</code></pre>

```
配置文件不存在，使用默认设置
```

### 11.2 CSV：别自己 split

自己用 `strsplit` 拆 CSV 只在一个前提下正确：数据里没有逗号、没有引号、没有换行。现实中的数据三条全占，所以用 `std.csv`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> std.csv <span style="color:#9b2393;font-weight:600">as</span> csv

<span style="color:#9b2393;font-weight:600">var</span> 文本 = <span style="color:#0a7d3f">"姓名,分数\n小明,88\n小红,92\n"</span>
<span style="color:#9b2393;font-weight:600">var</span> 行 = csv.parse(文本)
<span style="color:#0b7285">print</span>(行)
<span style="color:#0b7285">print</span>(csv.stringify(行))
<span style="color:#0b7285">print</span>(csv.column(行, <span style="color:#b25000">1</span>))</code></pre>

```
[['姓名', '分数'], ['小明', '88'], ['小红', '92']]
姓名,分数
小明,88
小红,92
['分数', '88', '92']
```

`parse` 给你"列表的列表"，第一行通常是表头，要自己跳过。`column` 直接取某一列，很方便。所有值都是字符串，数字要自己 `to_num`。

一个必须自己写的辅助函数：表头 + 记录转成字典列表。这样后面按列名取值，代码可读性立刻上一个台阶。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> std.csv <span style="color:#9b2393;font-weight:600">as</span> csv

<span style="color:#9b2393;font-weight:600">def</span> 转字典列表(文本)
    <span style="color:#9b2393;font-weight:600">var</span> 行 = csv.parse(文本)
    <span style="color:#9b2393;font-weight:600">var</span> 表头 = 行[<span style="color:#b25000">0</span>]
    <span style="color:#9b2393;font-weight:600">var</span> 结果 = []
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(行))
        <span style="color:#9b2393;font-weight:600">var</span> 记录 = {}
        <span style="color:#9b2393;font-weight:600">for</span> j <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(表头))
            记录[表头[j]] = 行[i][j]
        <span style="color:#0b7285">arrappend</span>(结果, 记录)
    <span style="color:#9b2393;font-weight:600">return</span> 结果

<span style="color:#9b2393;font-weight:600">var</span> 数据 = 转字典列表(<span style="color:#0a7d3f">"姓名,分数\n小明,88\n小红,92\n"</span>)
<span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> 数据
    <span style="color:#0b7285">print</span>(人[<span style="color:#0a7d3f">"姓名"</span>], <span style="color:#0b7285">to_num</span>(人[<span style="color:#0a7d3f">"分数"</span>]) + <span style="color:#b25000">1</span>)</code></pre>

```
小明 89
小红 93
```

### 11.3 JSON：和外部世界对话的标准格式

内建 `json_encode` / `json_decode` 是最省事的一对：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 数据 = {<span style="color:#0a7d3f">"班级"</span>: <span style="color:#0a7d3f">"初一(3)班"</span>, <span style="color:#0a7d3f">"人数"</span>: <span style="color:#b25000">42</span>, <span style="color:#0a7d3f">"名单"</span>: [<span style="color:#0a7d3f">"小明"</span>, <span style="color:#0a7d3f">"小红"</span>]}
<span style="color:#9b2393;font-weight:600">var</span> 串 = <span style="color:#0b7285">json_encode</span>(数据)
<span style="color:#0b7285">print</span>(串)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">json_decode</span>(串)[<span style="color:#0a7d3f">"名单"</span>])</code></pre>

```
{"班级":"初一(3)班","人数":42,"名单":["小明","小红"]}
['小明', '小红']
```

输出是紧凑格式（没有空格和缩进），适合存机器读的文件。要给人看，标准库里的 `std.json.stringify` 支持格式化输出。

解码时要注意：JSON 里的对象变成字典，数组变成列表，但**数字永远是浮点还是整数**取决于字符串本身有没有小数点。如果你的数据里有 ID，别指望它保持字符串，要显式 `to_str`。

一个实用的坑：JSON 自己的双引号要转义，写起来难看，但**别想着用单引号绕**——单引号字符串里塞双引号，编译器会当场翻脸：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">json_decode</span>(<span style="color:#0a7d3f">'{"b": 1}'</span>)[<span style="color:#0a7d3f">"b"</span>])</code></pre>

```
第 1 行: 期望  )  实际  b
第 1 行: 期望  )  实际  ": 1}"
第 1 行: 编译失败，不生成产物
```

正确写法是老老实实转义：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">json_decode</span>(<span style="color:#0a7d3f">"{\"b\": 1}"</span>)[<span style="color:#0a7d3f">"b"</span>])</code></pre>

```
1
```

如果 JSON 长到转义得手抽筋，就别写成字面量了——先 `fileread` 从文件读进来，字符串里的引号不用你操心。

### 11.4 正则：能用，但别指望完整

内建正则有三个函数：`regex_match`（整串匹配）、`regex_find`（找出所有匹配）、`regex_replace`（替换）。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0b7285">regex_match</span>(<span style="color:#0a7d3f">"abc"</span>, <span style="color:#0a7d3f">"abc"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">regex_match</span>(<span style="color:#0a7d3f">"1234"</span>, <span style="color:#0a7d3f">"^[0-9][0-9][0-9][0-9]$"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">regex_replace</span>(<span style="color:#0a7d3f">"a1b2"</span>, <span style="color:#0a7d3f">"[0-9]"</span>, <span style="color:#0a7d3f">"#"</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">regex_find</span>(<span style="color:#0a7d3f">"a1b22"</span>, <span style="color:#0a7d3f">"[0-9]+"</span>))</code></pre>

```
True
True
a#b#
['1', '22']
```

这里有一个必须记住的坑：**`{n}` 量词不生效，而且不报错。** 实测 `regex_match("1234", "^[0-9]{4}$")` 返回 `False`，同样的意思写成 `[0-9][0-9][0-9][0-9]` 就是 `True`。这种"静默返回错误结果"的坑比报错危险得多，写校验逻辑时会漏掉非法输入。

结论：校验用正则时，只用 `*`、`+`、`?`、字符类和锚点，不要用 `{n}`、不要用命名分组。复杂的校验用代码逐字符判断，反而更可靠。

### 11.5 时间与计时

`std.time` 提供毫秒、秒、友好格式三件事。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> std.time <span style="color:#9b2393;font-weight:600">as</span> t

<span style="color:#9b2393;font-weight:600">var</span> t0 = t.ms()
<span style="color:#9b2393;font-weight:600">var</span> 总 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">200000</span>)
    总 += i
<span style="color:#9b2393;font-weight:600">var</span> 用时 = t.ms() - t0
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"20 万次累加是否超过 100 毫秒："</span>, 用时 &gt; <span style="color:#b25000">100</span>)
<span style="color:#0b7285">print</span>(t.human(<span style="color:#b25000">90000</span>))</code></pre>

```
20 万次累加是否超过 100 毫秒： False
1.5 min 0.0 s
```

示例故意只打"有没有超过 100 毫秒"，不打那个毫秒数本身——**因为那个数每次都不一样**，写进教材就是对不上。想看具体数字，把 `用时` 直接 `print` 出来即可。

`t.ms()` 返回浮点毫秒，所以两个一减就是精确耗时，单位是毫秒。**这个数字每次都不一样，别抄**：本机（Ryzen 5 7520U）走原生后端时 20 万次整数累加大约在 0.008–0.02 之间跳，同一台机器跑三轮也会差一倍。测性能时最少跑三轮取中位数，单次测量受系统负载影响很大。

顺带一个值得注意的对比：这本书早先的版本里同一段代码是 `0.58` 毫秒，现在是 `0.01` 量级——**不是计时坏了，是执行路径从解释器换成了原生编译产物**，快了五十倍左右。看到数字突然小一个量级，先想"跑的是哪条路"，再想"是不是漏算了"。

`t.human` 把毫秒转成"分秒"可读形式，做进度提示时直接用它。

内建还有 `now()`（当前时间戳）和 `sleep(毫秒)`（暂停）。`sleep` 在写轮询、限速、动画时用得上，但不要用它来"等文件写完"，那是靠运气编程。

### 11.6 陷阱

一、`fileread` 对不存在的文件直接报错，先 `fileexists`。

二、`filelist` 返回的是名字列表，不是完整路径，拼路径要用 `std.path.join`。

三、CSV 的每个值都是字符串，直接相加会得到 `"8892"` 而不是 `180`。

四、`{n}` 正则量词不生效。

五、写文件是覆盖，追加要用 `writeln` 或者自己读了再拼。

六、路径里的反斜杠在字符串里是转义符。Windows 路径要么写 `C:\\Users\\...`，要么用 `/`（实测可用）。

### 11.7 停下来，聊两句

**作者独白：** 我用 `split(",")` 解一份名单，测试数据干干净净，跑真实数据时全乱了——里面有个字段写的是"南昌, 青山湖"。那一刻我明白：测试数据的干净程度，会骗你很久。

**问：** 写文件时换行符为什么变了？

**答：** 在这套运行时里 `\n` 落盘会变成 `\r\n`。做文本比对、算哈希、和别的系统对接时都要留意这一点。

**问：** 正则的 `\d{3}` 为什么永远匹配失败，还不报错？

**答：** `{n}` 量词不生效，而且静默返回 False。用重复字符类代替，比如 `\d\d\d`。

**问：** 文件读完要不要关？

**答：** 一次性读完的函数自己会关。自己打开的句柄要用 `try` / `finally`（或 `with`）收尾。

### 11.8 过关标准

1. 写一个函数：读一个文本文件，返回行数、字数和最长的一行。
2. 把一份 CSV 转成 JSON 文件，字段名保持不变。
3. 用 `regex_find` 找出文本里所有形如日期的片段（不要用 `{n}`）。
4. 用 `t.ms()` 测出"给一万个元素排序"的耗时，并解释为什么单次测量不可靠。


> **三分钟挑战 · 第 11 章**
> 同一段计时程序连跑两次，打印的毫秒数会一样吗？
> 答案和为什么在附录 G。


> **彩蛋 · 第 11 章**
> Windows 上 `filewrite` 写的换行是 CRLF，两个字节。你在 Python 里数出来是 2，不是 1。

这章做完了？去网页版判「第 11 章」那五道题——同一批题，判完盖章。

## 12 并发

> **事故速报 · 第 12 章**
> 四个线程各加一次，结果是 4。他把循环改成四千次，结果不是四千。
> 没有报错，没有警告，只有一个比想象小一点的数。

**前置**　第 11 章　｜　**约**　50 分钟　｜　**学完能**　起线程、用通道传消息，从此不再写 `make(0)`


### 事件：四个线程更慢

小满要读四十个文件算总分。单线程跑了十二秒左右。

她听说"多线程更快"，于是开了四个线程。

跑了十三秒。

多了一秒，还多了一堆看不懂的输出顺序。

她把代码发到群里："我是不是哪里写错了？"

老周回了四个字："没写错。"然后补了一段：读文件真正花时间的是"等硬盘"。四个线程确实能一起等，但读完都要往同一个变量里累加，那一个变量只能一个人写。四个人排队写，还要加锁，锁本身也要时间。

"所以你花了更多的手续费，买了一个并不存在的加速。"

那天最有用的一句话是：**并发不是让事情变快，是让等待重叠。**

四十个文件后来没走并发，改成先全部读进内存，再一次性算。九秒。

并发是唯一一个"加了反而更慢、加了反而更容易出错"的技术。

所以这一章第一句话不是"线程怎么开"，而是"先问自己要不要开"。第 12.1 节会给你三条判断线，其中任何一条不满足，老老实实写单线程反而更快。

### 12.1 先明确边界

Impor 的线程是真正的操作系统线程，但解释器内部有一把全局解释锁，所以**纯计算任务开多线程不会变快**。多线程的价值在两类场景：I/O 等待（读文件、等网络）、以及把任务丢给 C 后端编译出的原生代码。

这条前提先讲清楚，可以省掉你"开了八个线程为什么只快了一点"的困惑。

### 12.2 线程：曾经生成不出来，5.17 修好了

设计上 `std.thread` 有五个动作：`spawn` 起线程、`join` 等它结束、`alive` 查状态、`current` 拿当前线程、`cpus` 看核数。写法是：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> std.thread <span style="color:#9b2393;font-weight:600">as</span> th

<span style="color:#9b2393;font-weight:600">def</span> 干活()
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"线程在跑"</span>)

<span style="color:#9b2393;font-weight:600">var</span> 句柄 = th.spawn(干活)
th.join(句柄)
<span style="color:#0b7285">print</span>(th.cpus())</code></pre>

```
线程在跑
8
```

最后那个数字是这台机器的核数，你的机器上可能是 4、8、16，不一样才对。

这段在 5.17.10 及之前跑不了。当时的 C 后端生不出这个模块，连最简的一句也过不去。下面这段是**旧版本留下的报错原文，原样引用，不要当成现在能复现的输出**——现在同一段代码直接打印 `8`：

```text
use std.thread
print(cpus())

out2.c:9499: error: 'fob_c_job' undeclared
第 84 行: C 编译失败，未生成产物
```

`fob_c_job` 是线程任务的内部结构名：编译器在生成的 C 里引用了它，却没把定义一起放进去。`import std.thread`、`import ... as`、`use` 加直接写函数名，三条路都是同一个错。5.17 把定义补齐，现在三条路都通。

这段记录留着有用：**"某个模块在某个后端上生不出来"是真实存在的一类故障，而且报错会伪装成你的语法问题。** 判据是报错里出现 `fob_*` 这种内部符号名——那不是你写错了，是生成的 C 引用了一个没定义的结构，换后端或升版本，别去改代码。

除了手工 `spawn`，`std.thread` 还给两个并行原语：`map_parallel` 和 `range_parallel`，把一段映射任务直接撒到多核上，比自己起一串线程省事。

串行写法仍然要会，它是并行算错时的退路：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 干活(i)
    <span style="color:#9b2393;font-weight:600">return</span> i * i

<span style="color:#9b2393;font-weight:600">var</span> 结果 = []
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">4</span>)
    <span style="color:#0b7285">arrappend</span>(结果, 干活(i))
<span style="color:#0b7285">print</span>(结果)</code></pre>

```
[0, 1, 4, 9]
```

12.1 说的"解释器内部有全局锁，纯计算开线程也不变快"依然成立，只是现在连"开了也不变快"这一步都到不了。等这个模块修好，把本节整段换回来即可。

### 12.3 通道：同上，现在也别用

通道的思想是"不共享内存，只传消息"：一方往里放，另一方往外取。API 设计是 `ch.make(容量)` / `ch.send` / `ch.recv` / `ch.drain` / `ch.close`。

实测先炸在名字解析上：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.channel <span style="color:#9b2393;font-weight:600">as</span> ch
<span style="color:#9b2393;font-weight:600">var</span> c = ch.make(<span style="color:#b25000">4</span>)
ch.send(c, <span style="color:#b25000">1</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">len</span>(ch.drain(c)))</code></pre>

```
第189行: NameError: 名字未定义：ch [E1008]
```

第 189 行是 `use` 把模块正文整体内联后的行号，不是你文件里的行号——看到大得离谱的行号先想到这一条。报错本身说的是 `use ... as` 根本没建立 `ch` 这个别名（第 45 章讲过，`use` 不许配 `as`）。去掉 `as` 也没用——通道模块本身依赖线程模块，后面那关还在。

**现在想练"生产 → 排队 → 消费"这个结构，就用列表当队列、串行跑：**

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 队列 = []
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">5</span>)
    <span style="color:#0b7285">arrappend</span>(队列, i)

<span style="color:#9b2393;font-weight:600">var</span> 和 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> v <span style="color:#9b2393;font-weight:600">in</span> 队列
    和 += v
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"队列求和:"</span>, 和)</code></pre>

```
队列求和: 10
```

它和真通道只差"并行"这一层，代码骨架完全一样。以后换回 `std.channel`，改的是取数的三行，不是整个结构。

**一条踩过的坑，留着比删掉有用。** 最早这例子写的是 `ch.make(0)`（无缓冲），而且 `drain` 写在 `join` 之前，书上印着"通道求和: 10"，实测却是 0——不报错、不警告。因为无缓冲通道里一刻也没有"存着的消息"，`drain` 去取的时候队列是空的，取完就返回，生产方还在那边阻塞着等发送。**先等生产方结束，再收尾取数据**，这条纪律在串行版里同样成立。

并发代码最难的地方就在这儿：**错误不会举手，它只是给你一个更小的数。**

等 `std.channel` 修好，要补的是 `recv`（取一个，没有就阻塞）、`try_recv`（非阻塞取）、`recv_timeout`（超时取）、`select`（多个通道里挑一个）。

### 12.4 锁、原子量、线程池

这一节是第 12 章里唯一"真能跑"的部分。`std.sync` 提供互斥锁 `make_lock` / `lock` / `unlock`，以及条件变量 `make_cond` / `wait` / `notify`。用法是标准的"加锁、改、解锁"，关键纪律是**每条执行路径都要解锁**，包括提前 `return` 的那条，否则整段代码会永久挂死。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.sync
<span style="color:#9b2393;font-weight:600">var</span> 锁 = make_lock()
lock(锁)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"已加锁"</span>)
unlock(锁)</code></pre>

```
已加锁
```


内建还提供原子操作：`atomic_new`、`atomic_add`、`atomic_load`、`atomic_store`、`atomic_cas`、`atomic_exchange`。计数器、标志位这类"一个数字的并发修改"，用原子操作比锁快得多，也不会死锁。

`std.pool` 是线程池：`new_pool(n)` 起 n 个工人，`submit(p, 函数)` 提交任务，`shutdown(p)` 收工。任务多且每个都很短时，线程池比"每个任务起一个线程"省得多，因为线程创建本身有成本。

不过它同样建在 `std.thread` 上，属于"现在调不动"的一类。这一章能落地的只有**锁和原子量**两样，其余等模块修好。

### 12.5 并发写代码的四条纪律

一、能不共享就不共享。通道、消息、返回值，永远优先于共享变量。

二、必须共享时，只用一个锁保护一组相关的数据，不要为每个字段各配一把锁。

三、不要在持锁期间做 I/O 或 `sleep`。

四、先写单线程版本跑对，再加并发。并发 bug 的调试成本是单线程的十倍以上，不要在错误的算法上叠加并发。

### 12.6 停下来，聊两句

**作者独白：** 我第一次用线程，是给一个纯计算的任务加了 4 个线程，期待快四倍，结果比单线程还慢。原因不复杂：四个线程抢同一个锁，加上开销，净亏。并发不是提速按钮。

**问：** 那什么任务适合并发？

**答：** 等着的任务：读文件、等网络、睡一会儿。算得快的任务，并发只会增加调度成本。

**问：** 线程之间怎么传数据？

**答：** 首选通道。共享变量加锁也能做，但那是给不得不这么做的地方准备的。

**问：** 怎么知道它真的并行？

**答：** 看核数。设计中有 `th.cpus()`，但线程模块在 5.17 生成不了代码，现在只能靠系统任务管理器看。

### 12.7 过关标准

这一章的练习要分两批做。第一批现在就能做：

1. 写出"加锁、改、解锁"的完整骨架，并指出提前返回时最容易漏掉哪一步。
2. 用 `atomic_new` / `atomic_add` / `atomic_load` 写一个计数器，累加一百次后打印结果。
3. 说出为什么纯计算任务开多线程不会变快。

第二批等 `std.thread` 修好再做：

4. 用四个线程分别计算一段区间的和，最后合并结果。
5. 用通道实现"生产者每秒产出一个数字，消费者累加"，跑够五个数就退出。


> **三分钟挑战 · 第 12 章**
> 无缓冲通道 `ch.make(0)`，`join` 之前就 `drain`，求和是几？
> 答案和为什么在附录 G。（这题现在只能读不能跑——`std.channel` 同样生成不出代码。）



> **★ 彩蛋 · 第 12 章**
> 12.3 那个印出 `0` 的通道，容量写的是 `0`。`0` 不是「很小」，是「没有」。

这章做完了？去网页版判「第 12 章」那五道题——同一批题，判完盖章。

## 13 工具链

> **事故速报 · 第 13 章**
> 他把 `imporc` 敲进终端，得到一句 `E1099 fileread：无法打开文件`。
> 他以为自己把工具编坏了，重装了一次运行时，报错一模一样。

**前置**　第 12 章　｜　**约**　40 分钟　｜　**学完能**　用 `fmt` / `lint` / `check-types` / `explain` 自己给自己做体检


### 事件：半小时的 print

有个 bug：某个分支永远不进。

阿哲的办法是插 `print`。第一个 print 正常，再插一个，也正常，再插第三个……

半小时后，文件里躺着十七个 `print`，代码被切成一段一段，他自己也看不清流程了。更糟的是，最后那个 print 输出的值是对的，说明问题在别处。

小满接过键盘，删掉所有 print，把脚本挂进调试器，在函数入口下了一个断点，按 F5。

三分钟后她说："第 12 行，`总人数` 是 0。"（顺带说一句：书里以前这条命令写作 `run-dbg`，那是 CPython 时代转发调试器的壳；5.17 的原生 CLI 没有这个子命令，调试走 DAP，由编辑器那一侧接管。）

"怎么可能，明明在上一行赋过值。"

"你赋值的那一行在 if 里面，没进去。"

阿哲看了很久，说了一句很实在的话："我不是不会查 bug，我是不会停下来。"

插 print 的本质是"边猜边试"，调试器的本质是"看一眼再决定"。前者你不会知道自己错了，因为每个 print 都在给你一点安慰。

这一章讲三道静态关口和那个调试器。它们不会让你变聪明，只会让你少花时间在错误的方向上。

这一章教的东西，短期看是"额外的步骤"，长期看是"你和不加班之间的距离"。

三道静态关口加一个调试器，全部加起来不到十分钟就能学会。它们不会让你的程序变聪明，但会让你在程序变蠢的那一刻，五分钟内找到是哪一行。

### 13.1 三道静态关口

写代码的过程中有三道关口，越早过越省时间。

`impor check 文件.impor` 只解析不执行，几毫秒出结果。语法错误、括号不配对、文件不存在，都在这一步暴露。

`impor lint 文件.impor` 做语义检查：未定义变量、声明了没用的变量、导入了没用的模块、永远执行不到的代码。

`impor fmt 文件.impor` 统一排版：缩进 4 空格、清理行尾空格、压缩多余空行、规范运算符两侧空格。只读版本是 `impor fmt 文件.impor --check`：干净回 0，需要整理就打一行「文件: 未格式化」回 1，CI 里用它。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：待整理.impor</span>
<span style="color:#9b2393;font-weight:600">var</span>   a=<span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">var</span> b   =   <span style="color:#b25000">2</span>
<span style="color:#0b7285">print</span>( a+b )</code></pre>

跑一次 `impor fmt 待整理.impor` 之后，多余空格会被清掉，`a+b` 变成 `a + b`。这类改动不值得争论，交给工具，团队就永远不会有"空格还是制表符"的战争。

`lint --fix` 还能自动干活：删掉没用的导入，给没用的变量加下划线前缀（下划线开头即"我知道它没用"）。`lint --style` 会额外报"不推荐写法"，比如魔法数字、函数太长、命名不规范。

个别时候你确实要保留一段"看起来有问题"的代码，用行内抑制或文件级抑制：在那一行写 `impor-lint-ignore`，或在文件头写 `impor-lint-ignore-file`，也可以在 `impor.toml` 的 `[lint]` 段里永久关掉某条规则。抑制要写理由，否则三个月后没人知道为什么这里被豁免。

### 13.2 写测试

先纠一个版本差异，免得你敲一条不存在的命令：**5.17 的原生 CLI 里，`impor test` 跑的是 conformance 一致性用例，不是你的测试目录。** 拿一个放满测试文件的目录去喂它，它只会报"用例 0 个"。用户自己的测试，现在走标准库 `std.test`，然后照常 `impor run`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：测试.impor</span>
<span style="color:#9b2393;font-weight:600">import</span> std.test <span style="color:#9b2393;font-weight:600">as</span> t

<span style="color:#9b2393;font-weight:600">def</span> 相加(a, b)
    <span style="color:#9b2393;font-weight:600">return</span> a + b

t.eq(相加(<span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>), <span style="color:#b25000">5</span>, <span style="color:#0a7d3f">"二加三"</span>)
t.eq(相加(-<span style="color:#b25000">1</span>, <span style="color:#b25000">1</span>), <span style="color:#b25000">0</span>, <span style="color:#0a7d3f">"负一加一"</span>)
t.ok(相加(<span style="color:#b25000">0</span>, <span style="color:#b25000">0</span>) == <span style="color:#b25000">0</span>, <span style="color:#0a7d3f">"零加零"</span>)
t.summary()</code></pre>

```
用例 3：通过 3，失败 0
```

顺带记一个实测数字，免得你以为那条命令是"随手一敲"：`impor test` 全量跑一遍很慢——这台机器（Ryzen 5 7520U）一条用例 20～25 秒，153 条约 **1 小时**。慢的不是用例本身，是每条都要把 35 万行 C 运行库重新过一遍 tcc。想只验几条：`impor test 03_ --limit 5`；想先看清单：`impor test --list`。

`t.eq` 记一次"相等"，`t.ok` 记一次"成立"，`t.ne` 记"不等"，`t.nearly` 记"浮点近似"，每次带着用例名。`t.summary()` 打总数，失败时逐条列出"期望 X，实际 Y（用例名）"，并且返回值就是 `失败数 == 0`——所以进 CI 只需要再补一句：`if not t.summary() { exit(1) }`。

内建的 `assert` 仍然在，它是另一类东西：**断言失败会让整个程序立即中止**，适合"必须成立的内部前提"（比如函数入口的参数范围），不适合"要一次看全部失败项"的场合。写测试时两者配合：前提用 `assert`，结果用 `t.eq`。

### 13.3 查文档

`impor doc` 不是"生成接口文档"，它是**在官方文档里做全文检索**：把 `README.md` 和 `docs/` 下 188 篇 Markdown 逐行扫一遍，命中就打「文件:行号: 那一行」。

```
impor doc 大整数
```

```
docs/3.13-后端能力边界.md:7: | 整数 | Python 大整数 | Python 大整数 | int64，溢出报错 |
docs/3.13-后端能力边界.md:25: 把 C 后端的大整数、自定义异常、完整闭包补齐，工作量远大于一个补丁版本；…
docs/3.13-硬伤整改对照.md:14: | 4 | 两个后端语义分叉（大整数 vs int64、C 无自定义异常） | 承认分叉，改发布口径… |
```

不带参数时打的是一张索引，告诉你哪一篇讲什么：

```
impor doc
```

```
Impor 文档索引（docs/ 下共 188 篇 Markdown）
  README.md                 总说明与能力表
  docs/快速上手.md           三分钟上手
  docs/语言规范.md           语言规范全文
  docs/spec-5.17.md          5.17 规范
  docs/原生CLI.md            本 CLI 的子命令说明
  docs/errors.md             错误码手册（配 impor explain）
  docs/新手教程.md           逐章教程
  docs/写法规范.md           fmt 的格式化规则
```

两条规矩：命中上限 30 条，超了会让你把关键词写窄一点；一条都没命中时**退出码是 1**，所以脚本里可以拿它当"文档里到底有没有这回事"的判据。

至于"从 `##` 注释里抽接口文档"，原生管线没有这个命令。真需要 docgen，`impor ast 文件.impor` 会把语法树打成一行 JSON（带 `kind` / `line` / `name`），自己接几十行脚本就是个小生成器。

### 13.4 调试

原生 CLI 没有 `run-dbg` 这个子命令。要单步、设断点、看调用栈，走 DAP：在支持 DAP 的编辑器里挂上 Impor 适配器，按 F5，断点停在你想看的那一行，鼠标悬到变量上就能读到值。它比在代码里到处插 `print` 高效得多，尤其是排查"值什么时候被改坏的"。

不想离开编辑器时，另一个办法是环境变量：

```
set IMPOR_DEBUG=1
impor run 程序.impor
```

它会让报错附带完整的调试栈，包括每个栈帧的函数名和行号。

### 13.5 查语法与查错误

语法条目表 属于旧的 CPython 工具链，原生管线不再提供它——跑下去会明确回一句 `impor: syntax 没有原生实现`，退出码 3。想知道一个内建函数怎么用，三条路，都由语言自己回答：

```
impor doc print
```

命的每一行都是官方文档里的原文，比任何二手说明都准。另外两条：`docs/语言规范.md` 里的内建函数表（最权威的签名），以及 `impor ast 文件.impor`（直接看解析出来的形状）。

看不懂错误码，问：

```
impor explain E1008
```

想确认 `import` 写的路径到底能不能被找到，用：

```
impor check-imports 程序.impor
```

它把每个 `import "x"` / `from x` 对着磁盘逐一核对，找不到就逐条列出来、退出码非 0：

```
  程序.impor:1  找不到 不存在的模块
```

`import` 报"模块未找到"时，第一个该跑的就是它。（旧版的 `impor list-modules` 属于 CPython 工具链，现在同样没有了。）

### 13.6 编辑器

`impor lsp` 也属于旧工具链，现在没有这个子命令了——LSP 由编辑器自己起，不占你一个终端窗口。两个入口：

- 图形版：`Impor编辑器.exe`（桌面快捷方式 `impor-ide`），自带 LSP 与 DAP，按 F5 就能下断点、单步、看变量
- 终端版：`impor editor`，纯键盘、没有窗口，改一个小脚本够用

LSP 给的是四样东西：实时诊断（保存前就能看到语法错误和未定义变量）、跳转定义（F12 跳到函数声明）、悬停提示（鼠标放上去看签名）、大纲视图（一个文件里有哪些函数）。

想在 VS Code 里用，扩展源码在 `vscode-impor/` 目录：开发模式进目录 `npm install` 再按 F5；或者装打包好的 `vscode-impor-4.2.0.vsix`：

```
code --install-extension vscode-impor-4.2.0.vsix
```

写超过五十行的项目，装编辑器扩展的收益最高。它能把你从"改一行、跑一次、看报错、再改"的循环里救出来。

### 13.7 停下来，聊两句

**作者独白：** 有个 bug 我靠插 `print` 找了半小时，越插越乱，最后把文件翻成了筛子。换成调试器下断点之后，三分钟就看到变量在第 12 行是错的。工具不改变你的智力，只改变你浪费的时间。

**问：** `check` 和 `lint` 有什么区别？

**答：** `check` 只看语法能不能过，`lint` 会看语义，比如用了未定义的变量。前者保证"能解析"，后者保证"可能有意义"。

**问：** `fmt` 会不会改坏我的排版？

**答：** 它只改缩进和空格。想先看差异、不动文件，用 `impor fmt 文件.impor --check`：干净时退出码 0，需要整理时打一行「文件: 未格式化」并回 1。旧版的 `check-fmt` 是 CPython 工具链的东西，已经没有了。

**问：** 测试要写多少才够？

**答：** 每个分支一条，边界一条。写十条测试比手点一小时划算，而且第二天它还替你测。

### 13.8 过关标准

1. 拿一段故意写乱的代码，先 `impor fmt 文件.impor --check`（应回 1），再 `impor fmt 文件.impor`（应回 0），说出两条命令对文件的差别。
2. 用 `std.test` 写三条 `t.eq`，其中一条故意失败，确认 `t.summary()` 把失败项列出来、返回 `False`，而程序**继续往下跑**（这跟 `expect`/`assert` 一失败就中止是两码事）。
3. 跑 `impor doc 关键词`，把命中的那一行原文找出来，说出它在哪一篇的哪一行。
4. 用 `impor explain E1008` 查一个错误码，再写一段能触发它的代码，确认报的就是这个码。

### 彩蛋四｜2.39 秒和 0.0164 秒

同一个 fib 算法，同一份源码。解释器跑约 2.39 秒，编成原生 exe 跑约 0.0164 秒，差 145 倍。

问题：这 145 倍里，有多少来自"少了解释器的每一步判断"？有多少来自"C 编译器替它做了优化"？哪一个占比更大？

提示：第 14 章的全景表和第 16 章的执行链。答案见附录 G。

> **三分钟挑战 · 第 13 章**
> 同一段 `print(报数(1), 报数(2))`，`impor run` 和 `impor build` 出来的 exe，输出顺序一样吗？
> 答案和为什么在附录 G。


> **彩蛋 · 第 13 章**
> `impor explain E2007` 会告诉你：那不是你写错了，是这门语言还没实现。

这章做完了？去网页版判「第 13 章」那五道题——同一批题，判完盖章。



## 第五部分 精通

前面四部分，你是这门语言的使用者。这一部分，你要开始当它的作者。

分界线很清楚：使用者关心"这段代码对不对"，作者关心"为什么这段代码能得到这个结果"。前者查文档就够，后者必须读源码、看中间表示、改解释器、跑门禁。

这也是为什么第 14 章要先把六个后端讲透。不知道"同一段代码在七条路上分别是什么命运"，你就没法判断一个改动会不会在某个后端上悄悄变形。

前言里那张外号表，到这里开始派用场：老解是语义的裁判，小C 会当场拒绝它不会的活，机器匠只接标量活儿，字节码君要自己背箱子，瓦片工只往浏览器里铺。记住谁是谁，后面读源码会快很多。

## 14 七种跑法与性能

> **事故速报 · 第 14 章**
> 他把 `--big` 写在脚本名后面，跑了整晚。
> 第二天醒来，一个数都没多——那条开关被当成了脚本自己的参数，安安静静地扔掉。

**前置**　第 13 章　｜　**约**　40 分钟　｜　**学完能**　说清那 145 倍差在哪，并且在自己机器上测一次


### 事件：同学电脑上没有 Python

小满做了个成绩换算工具，想发给隔壁班用。

第一版是一堆 `.impor` 文件，同学打开就懵了：要先装 Python，再进目录，再敲命令。发了三次，三个人放弃。

第二次她编译成 exe，两百多 KB，同学双击就能跑，桌面上还留了个图标。

"那这个是不是什么都能编？"

她拿另一个用了 `class` 的脚本去试 `native`，被拒了，报错很干净：只支持标量过程式核心。

阿哲在旁边笑："所以你还得留两个版本？"

"不是两个版本，是两条路。"小满说，"看你要什么：要能跑，就用 `build`；要研究它怎么自己搓出机器码，才用 `native`。"

那天我们还发现一件事：同一个 fib 算法，解释器跑了两秒多，编成 exe 之后几乎瞬间完成。代码一个字没改，只换了条路。

那一晚阿哲的疑问变成了全章的问题：**为什么同一种语言，会有七种跑法？**

同一份源码，七种命运。有人跑 2.39 秒，有人跑 0.0164 秒，差了 145 倍——而代码一个字都没改。

这一章就把这 145 倍拆开给你看：差在哪、为什么、什么时候值得追。

### 14.1 全景表

同一份 `.impor` 源码可以走七条路执行。它们的语义定义只有一个——解释器——其他后端都以解释器的行为为准，对不齐的部分在编译期就明确拒绝，而不是悄悄算出另一个结果。

| 执行方式 | 命令 | 产物 | 支持范围 | 依赖 |
|---|---|---|---|---|
| 解释执行 | `run 文件` | 无 | 全部语法与标准库 | Python |
| 原生加速 | `run --native 文件` | 缓存的原生 exe | 可静态编译的子集，其余自动回落 | gcc 或 tcc |
| Python 转译 | `compile 文件` | `.py` | 全部语法 | Python |
| C 后端 | `build 文件` | `.exe`，`--lib` 出 `.dll+.h+.def` | 语法子集 | gcc，找不到则用内置 tcc |
| Native64 | `native 文件` | `.exe` | 标量过程式核心 | 无（自写机器码与 PE 头） |
| 字节码 | `vm run 文件` | `.ibc` | 过程式 + 闭包 + list/dict | 无 |
| WebAssembly | `wasm 文件` | `.wasm`、可选 `.html` | 与 C 后端同口径 | 无 LLVM、无 C 工具链 |

这张表里最值得停下来想一秒钟的是 Native64：它不调用 gcc、不调用链接器，指令编码、PE32+ 文件头、导入表全是这个项目自己写的 Python 模块生成的。这是"自己能长出编译器"这句话的具体含义。

表是并列的，真正难的是选。按下面这棵树走，五步之内一定能落到某一行：

1. **对方电脑上有没有 Python？** 没有 → 必须交一个自己能跑的东西，看第 2 步。有 → 三行路可选：直接 `run`（同机、只自己用）、`compile` 出 `.py`（对方有 Python 但不想装 Impor）、`pyz` 单文件（第 19 章，1.9 MB，对方有 Python 而没装 Impor）。
2. **对方是 32 位机器吗？** 是 → `build`，工具链会自动用内置 tcc，产物是 32 位 exe，这是唯一稳的选择。不是 → 看第 3 步。
3. **要不要 64 位、要不要快？** 要 → `build --cc gcc`（得先有 MinGW，产物约 250 KB，成品的运行速度接近手写 C）。不在乎 → `build` 让它自己挑工具链就行。
4. **脚本里有 class、import、try 这些吗？** 有 → `build` 会在编译期拒绝，改用 `vm`（`.ibc`，无 Python 也能开张）或老老实实 `run`。没有 → `build` 直接过。
5. **要放进网页吗？** 要 → `wasm`，顺带出一个 `.html`；不要 → 停在第 3 或第 4 步的结果上。

一句话版本：**没 Python 就编，32 位就 tcc，想快就 gcc，语法重就 vm，上网页就 wasm。** 其余情况，`run` 永远是对的答案。

### 14.2 run 的默认行为

直接在 `run` 后面跟文件，是最常用的方式。它现在默认带了一层优化：能静态编译的脚本先编成原生产物再执行，产物按源码指纹缓存，改一行就重编；子集外的脚本自动回落解释器，语义和输出完全一致。

实测首次运行会看到原生编译的日志（编译成功就安静执行，编译失败会打印 `[native] 编译失败（full 后端），改用下一档` 然后照常跑完）。这个日志不是错误，是告诉你"这一段走了慢通道"。

想强制走解释器，加 `--no-native`；想指定编译器，加 `--cc gcc` 或 `--cc tcc`；想调优化级别，用 `-O0` 到 `-O3`。

### 14.3 build：真的编出一个 exe

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：和.impor</span>
<span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">11</span>)
    s += i
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"和:"</span>, s)</code></pre>

```
和: 55
```

这一行是 `impor build 和.impor -o 和.exe` 编出来的 exe 跑出的结果；`build` 自己只多说一句 `和.impor : 已生成  和.exe`。实测结果：约 8 秒编译完成，得到约 250 KB 的独立 exe，双击即可运行，不依赖 Python。第一次跑还有一段原生编译缓存的耗时，第二次快很多。

这就是"脚本变工具"的分界线。给别人发一个 exe，比让他先装环境再跑脚本现实得多。

`build` 的选项值得记住几个：

```
--cc auto|tcc|gcc|路径   指定编译器
-O0 到 -O3              优化级别
--lib                   产出 C ABI 共享库（dll + h + def）
--dll                   产出启动器专用 DLL（只导出 impor_entry）
--c-source              产出 C 源码包，自己用 cl 或 gcc 编 64 位
--target win64|linux64  指定 64 位目标
--quiet                 只产出文件、不打印摘要
```

有一个必须知道的限制：内置 tcc 只能产出 32 位产物。要 64 位就必须有 x86_64 的 gcc，或者用 `--c-source` 拿到源码自己用 MSVC/clang 编译。`impor version` 会打印"C 后端：可用（tcc.exe）"这类信息，据此判断你手上是哪一档。

### 14.4 各后端拒绝什么

"能编译"和"跑得对"是两件事，Impor 用一张能力矩阵把每个后端对每个特性的态度记下来：支持、明确拒绝、或者算错了。第三种必须为零才允许发版。

各后端的边界大致是：

C 后端支持过程式核心加相当一部分容器与字符串操作，遇到不支持的结构在编译期报 `BackendError`；Native64 只支持标量过程式核心（int/bool/str/none、控制流、递归、print、最多 6 个参数、不含浮点与容器）；NVM 支持过程式核心加闭包、list、dict，但 class、import、try 会明确报错；WASM 与 C 后端同口径。

这条设计的价值：你永远不会遇到"编译成功了，但结果和解释器不一样"。要么过得去，要么当场告诉你过不去。

这句话对上面五个正式后端成立。还有一路必须单独说，因为它是"另一门语言"：随包发的 `impor/imporc.exe`——第 16.4 节那个用 Impor 自己写的自举编译器。它的口径不是"拒绝得少"，而是"能解析的语法少"：遇到不认识的写法直接报语法错，连编译期都进不去。

实测边界（5.17.2，逐一跑过）：

| 写法 | imporc 下的结果 |
|---|---|
| `def g(a: int, b: int)` | 5.17.2 起可解析。以前会把两个形参数成一个，生成的 C 里前向声明与定义参数个数不符 |
| `var n: int` 语句级注解 | 5.17.2 起可解析，注解被跳过 |
| 类字段、struct 字段后的 `: 类型` | 5.17.2 起可解析 |
| 中文标识符（`var 总和`、`class 计算器`） | 不支持，报 `无法识别的语句` |
| `interface` / `implements` | 不支持，报 `意外的缩进开始` |
| `"abc"[1]` 字面量下标 | 不支持，报 `期望 ) 实际 [` |
| `print(g(1), g(2))` | 能跑，但打印顺序是 `1`、`1 2`、`2`，与解释器的 `1`、`2`、`1 2` 相反，退出码同为 0 |

最后一行是最该警惕的一格：它不属于"明确拒绝"，属于"算出了另一个结果"。conformance 里为此专门加了 `100_eval_order.impor`，这条用例至今在自举那一路是红的——红着，是因为还没修完，不是为了好看。

所以第 14 章那张"七种跑法"的表，请按这个次序理解：解释器和五个正式后端是一套口径；`imporc` 是自举路上的半成品，用它之前先看这张边界表。

### 14.5 性能数字怎么读

基准测试里有一组固定口径的对比：斐波那契第 25 项，解释器约 2.39 秒，原生约 0.0164 秒，差两个数量级。这不是"语言快"，而是"同一个算法换了个执行层"，理解这一点才不会被数字误导。

还有两道门禁在守着这些数字：

```
python tools\bench_gate.py --check      # 性能：超基线 30% 或输出不符即失败
python tools\capability_gate.py --check # 语义：十个探针 × 三后端，任一格与矩阵不一致即失败
```

前者的基线记在 `bench/baseline.json`，还记录了编译器身份，所以"没装 64 位 gcc 的机器"会被判 `SKIP(cc)` 而不是误报性能退化；后者把"支持/明确拒绝/算错了"三种状态分开统计。

### 14.6 怎么选

日常写脚本：`run`，别想太多。

要发给别人用：`build` 出 exe，注意 32 位与 64 位的差别。

要在没有 Python 的机器上跑：`native`（只要标量核心）或 `vm`（要容器）。

要在网页里跑：`wasm --html`，直接得到一个双击就能在浏览器打开的演示页。

要研究编译器：`ir` 看中间表示，`vm dump` 看字节码反汇编，`native` 读机器码生成逻辑。

### 14.7 停下来，聊两句

**作者独白：** 我拿 `native` 编译一个用了 list 的脚本，被干净利落地拒绝，第一反应是"工具坏了"。其实它没错：机器匠只接标量活儿，容器一律不接。它拒绝你，是因为它不想给你一个算错的 exe。

**问：** 想要快，用哪个？

**答：** `build`。它走 C 后端，能力覆盖最全，编出来的 exe 能独立运行。`native` 是拿来研究"完全自足"的，不是日常工具。

**问：** tcc 编出来为什么只有 32 位？

**答：** 内置 tcc 就是 32 位的。要 64 位得请 gcc 到场。

**问：** 解释器和编译产物算出来的结果会不一样吗？

**答：** 不该不一样，语义以解释器为准，对不齐的后端在编译期就拒绝。真发现不一致，那就是 bug，去提。

### 14.8 过关标准

1. 把同一个脚本分别用 `run`、`build`、`compile` 跑一次，说出三者产物的区别。
2. 写一个用到 `class` 的脚本，用 `native` 编译并解释那条报错的含义。
3. 说出 tcc 与 gcc 在产物位数上的差异，以及绕过它的办法。
4. 用 `ir` 打印一个三行函数的中间表示，找出其中的跳转指令。


> **三分钟挑战 · 第 14 章**
> 同一段 fib：解释器、C 后端、原生快路径，哪个最快？差多少？
> 答案和为什么在附录 G。


> **彩蛋 · 第 14 章**
> `fib(25)` 解释器 2.39 秒，原生 0.0164 秒，差 145 倍。这两个数是同一台机器上跑出来的。

这章做完了？去网页版判「第 14 章」那五道题——同一批题，判完盖章。

## 15 与 C 互操作

> **事故速报 · 第 15 章**
> 他编出的 dll 被 C 程序调用，参数全错位。
> 两边打印出来的第一个数，差了 1。

**前置**　第 14 章　｜　**约**　50 分钟　｜　**学完能**　编出 dll 和头文件，让一份 C 程序真的调用到你写的函数


### 事件：永远成功的失败

阿哲想调一个系统函数，判断返回值是不是 `-1` 来看成功与否。

他写的是 `if 结果 == -1`。跑了一百次，从来没进过这个分支。

"看来每次都成功了。"

小满不放心，把结果打印出来：`4294967295`。

"这是什么数？"

"`-1` 换了个身份。"老周说，"C 那边返回的是 32 位，这边按无符号读，就是它。"

阿哲盯着这个十位数看了半天："那我怎么判？"

"按实际位宽判，或者让返回值先转成有符号再比。别拿一个符号位的数当普通数用。"

这件事之后，他第一次意识到：**跨语言调用不是"调个函数"，是两个世界在交换零件，规格对不上就会静默变形。**

这一章讲两个方向：把 Impor 编成库给 C 用，和从 Impor 调系统 DLL。两边都有一堆"看起来该这样"的坑。

这门语言的野心藏在这一章：它不只是"又一个脚本语言"，它想当"能和 C 交换器官的语言"。

两个方向都能通——你的 Impor 函数可以变成 dll 让 C 调，C 的 dll 也能被 Impor 调。代价是两边说好一套话术：谁分配的内存谁释放，整数多少位，字符串怎么传。话术对不上，程序不会报错，会直接崩给你看。

### 15.1 把 Impor 编成库给 C 用

`build --lib` 会把 Impor 函数导出成 C ABI，产出三个文件：`.dll`、`.h`、`.def`。

```
impor build 计算.impor --lib -o 计算
```

你会得到 `计算.dll`、`计算.h`、`计算.def`。头文件里的签名可以直接被 C、C++ 或者任何支持 C ABI 的语言调用。类型映射支持 int、float、bool、str、void、size_t、handle、ptr。

两条使用纪律：字符串返回值必须用 `impor_free_str()` 释放，否则每调一次漏一块内存；bool 在 C 侧是整型，不要当 C++ 的 `bool` 直接传引用。

要 64 位库，加 `--target win64`；工具链缺失时会明确报错，不会悄悄给你一个 32 位的东西。

### 15.2 从 Impor 调系统 DLL

反方向靠 FFI 的一组内建函数：`ffi_open` 打开动态库、`ffi_call` 调用函数、`ffi_alloc` 分配内存、`ffi_write_i64` / `ffi_read_i64` 读写整数、`ffi_write_str` / `ffi_read_str` 读写字符串。

一个调用需要三步：打开库拿到句柄、准备参数（按目标函数的签名决定用整数还是指针）、发起调用。

### 15.3 FFI 的三个硬约束

这三条是实测踩出来的，写在这里省你半天时间。

第一，绝对路径要走白名单。`ffi_call` 对绝对路径的 DLL 会检查根目录下的 `.impor/ffi_allow.json`，不在名单里就拒绝调用。这是安全设计，别想着绕。

第二，位宽会咬人。C 返回的 `-1` 在某些签名下会变成 `4294967295`，因为它按无符号 32 位解释。判断失败时不能只比 `== -1`，要按实际位宽处理。

第三，内存只能写不能随便读成大整数。`VirtualAlloc` 这类调用返回的地址可能是个很小的整数，别拿它去判断"分配成功了没有"。

### 15.4 什么时候值得上 FFI

判断标准很实际：这段逻辑是不是被调用几十万次的热点。是，就值得用 C 写、用 FFI 调；不是，用纯 Impor 写，可读性和可维护性更重要。用 FFI 换来的性能，往往会被调试成本吃回去。

### 15.5 停下来，聊两句

**作者独白：** 我调一个 DLL 函数，按惯例判断"返回值等于 -1 就是失败"。它从来没失败过，我以为是调用成功了，其实每次都在失败，只是返回的 `4294967295` 不等于 `-1`。位宽这件事，不看着它，它就不存在。

**问：** 什么时候值得上 FFI？

**答：** 只在它是热点的时候。调用几十万次的代码，值得用 C 写；一年跑三次的，纯 Impor 写更好改。

**问：** 字符串返回值为什么要手动释放？

**答：** 那块内存是 C 侧分配的，脚本的回收机制不管它。不调 `impor_free_str`，每调一次漏一块。

**问：** 为什么调本机 DLL 还要白名单？

**答：** 那是安全设计，防止脚本随手加载来路不明的库。要调用就把路径加进 `.impor/ffi_allow.json`，别想着绕。

### 15.6 过关标准

1. 说清 `--lib` 产出的三个文件各自的作用。
2. 说出字符串返回值为什么必须 `impor_free_str`。
3. 解释 `-1` 变成 `4294967295` 的原因，并写出正确的判断写法。
4. 举一个"不该用 FFI"的例子，并说明理由。


> **三分钟挑战 · 第 15 章**
> `imporc` 认识中文标识符吗？在旧版上会给你什么？
> 答案和为什么在附录 G。


> **彩蛋 · 第 15 章**
> 编出来的 dll 运行时**不依赖** Python。这一条如果反了，第 15 章整章都得重写。

这章做完了？去网页版判「第 15 章」那五道题——同一批题，判完盖章。

## 16 读源码：语言是怎么长出来的

> **事故速报 · 第 16 章**
> 他改了词法表里的一个关键字，第二天自举那一路全红。
> 编译器编译自己这件事没有中间状态：要么字节不变，要么从第一行开始红。

**前置**　第 15 章　｜　**约**　60 分钟　｜　**学完能**　从 `lexer.py` 一路追到一个内建函数的实现，知道它长在哪


### 事件：改三行，红七条

我想给 `print` 加一个"不换行"的开关。判断很简单：改解释器里那一行输出就行。

三行改完，跑测试，红了七条。

其中一条不是解释器的测试，是 C 后端的对拍。解释器学会了新玩法，编出来的 exe 不认，两边输出不一样。

老周看了结果，只问了一句："你改的是语义，还是只改了执行？"

那一刻我才明白，"加一个特性"从来不是改一个文件。它是一条链：词法认不认、语法过不过、解释器怎么算、编译器怎么翻、矩阵要不要更新、文档要不要补。

七条红里，五条是我该想到没想的。

这一章讲这条链。八十多个 Python 文件听着吓人，但一条语句的一生只有四个路口。

第一次打开这个项目的 `impor/` 目录，八十多个 Python 文件会把人劝退。

但语言和别的程序不一样：它的结构是被语法逼出来的，反而特别整齐。一条语句从文本变成结果，必经几个固定路口——词法、语法、语义、执行。八十个文件里真正关键的就十几个，其余是外挂。

这一章就是那张地图。读完之后，你应该能回答"我想让 `print` 少打印一个换行，该改哪一行"。

### 16.1 目录地图

`impor/` 目录八十多个 Python 模块，听着吓人，其实分层很清楚。按"一条语句的一生"来记，只需要认识十几个。

| 阶段 | 文件 | 职责 |
|---|---|---|
| 词法 | `lexer.py` | 源码切成记号，处理关键字、字符串、插值、缩进 |
| 语法 | `parser.py`、`ast_nodes.py` | 记号搭成抽象语法树 |
| 语义 | `typecheck.py`、`semantic.py`、`analysis.py` | 类型与作用域检查、静态分析 |
| 执行 | `interpreter.py`、`runtime.py`、`memory.py` | 树遍历解释器、运行时对象、内存模型 |
| 中间表示 | `ir.py`、`ir_lower.py`、`irop.py` | 三地址 IR 与降级 |
| 优化 | `ssa.py`、`monomorph.py`、`optc.py` | SSA 构造、单态化、寄存器分配 |
| 后端 | `native64.py`、`x64asm.py`、`pe64.py`、`elf64.py`、`nvm.py`、`wasm.py`、`ctrans.py`、`cfast.py`、`cabi.py` | 机器码、可执行文件格式、字节码、WASM、C 转译、C ABI |
| 内建与标准库 | `builtins.py`、`builtin_rt.py`、`builtin_manifest.py`、`stdlib.py` | 145 个内建的实现与清单 |
| 工具链 | `cli.py`、`fmt.py`、`lsp.py`、`dap.py`、`pkgmgr.py`、`diagnostics.py`、`errors.py` | 命令行、格式化、语言服务、调试适配、包管理、诊断 |
| 界面 | `editor*.py`、`splash.py`、`icons.py`、`i18n.py` | 图形编辑器 |
| 教学 | `teach.py`、`syntax_ref.py` | 语法查询与教学辅助 |

看到 `atod_rt.py`、`dtoa_rt.py`、`heap_rt.py`、`linux_rt.py` 这类以 `_rt` 结尾的，都是"运行时例程"：它们产出的不是 Python 逻辑，而是目标平台要用的机器码片段或 C 代码。

### 16.2 一条语句的一生

拿 `print(1 + 2)` 走一遍，你会同时理解编译原理和这个项目的结构。

第一步，`lexer.py` 把字符流切成记号：`ID(print)`、`(`、`NUM(1)`、`+`、`NUM(2)`、`)`。缩进和花括号在这一层就被识别成块结构，字符串的插值 `{...}` 也在这里被拆成"文本 + 表达式"的序列。

第二步，`parser.py` 按语法规则把这些记号搭成树：一个"调用"节点，被调者是 `print`，参数是一个"二元运算"节点。

第三步，`interpreter.py` 遍历这棵树：遇到调用节点就去查名字，查到内建函数就执行；执行前先求值参数，于是 `1 + 2` 走到加法分支，得到 3，再交给 print 输出。

第四步（可选），`ir_lower.py` 把树降成三地址形式，`ssa.py` 把它变成静态单赋值，后面的后端才能做寄存器分配和指令选择。

理解这条链之后，"为什么报错位置总是不准"就有答案了：语法错误发生在第二步，报的是记号位置；类型错误发生在第三步，报的是求值位置；后端拒绝发生在第四步之后，报的是"这个特性我不支持"。三种错误的成因完全不同，修法也完全不同。

### 16.3 想验证自己的理解，用 ir

`impor ir 文件.impor` 打出来的是**编译器生成的中间 C**，不是三地址 IR。`--stats`、`--run` 这两个开关现在被静默忽略——实测加上和不加，输出一模一样，所以别指望它替你数指令。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：inc1.impor</span>
<span style="color:#9b2393;font-weight:600">def</span> inc(x)
    <span style="color:#9b2393;font-weight:600">return</span> x + <span style="color:#b25000">1</span>

<span style="color:#0b7285">print</span>(inc(<span style="color:#b25000">41</span>))</code></pre>

```
42
```

在同一个目录里再敲 `impor ir inc1.impor --head 6`，屏幕上会多出这样一段（这是命令输出，不是程序输出）：

> # _ir_inc1.c（只显示前 6 行）
> /* by imporc.impor (self-hosted) */
>
> /* Impor C 运行库 —— 由 impor build 自动内嵌，勿手改 */
> #include <stdio.h>
> #include <stdlib.h>
> #include <string.h>

这条命令打出来的是**中间 C**——`impor build` 真正喂给 tcc 的那一份，405 KB 里有九千多行是内嵌运行库，你自己的代码在很后面。`--head N` 控制显示多少行（不给就是 80）；这份 C 会以 `<产物名>.c` 落在当前目录，想看自己的函数直接在文件里搜函数名。

**一个实测的坑：脚本名别用中文。** 跑 `impor ir 加一.impor`，会得到 `impor ir: 没有拿到中间 C（_build_tmp 里没找到 _ir_加一.c）`——生成中间 C 那一侧把中文清洗成了下划线，取 C 那一侧还按原名找，于是对不上。改成 ASCII 名字（`inc1.impor`）立刻正常。全书示例文件名偏好 ASCII，就是这个原因。

关于这一节，有一笔账要交代：2026-12-18 之前 `impor ir` 只会报 `impor ir: 没有拿到中间 C（out2.c 缺失）`，看上去是 ir 这个命令坏了。实际是两处：

1. `impor.cmd` 的子命令白名单把 `ir` 转给了旧 Python 链路，压根没进原生 CLI（见 1.2 第三个坑）。
2. 就算进了原生 CLI，`keep_c` 还在找 cwd 里的 `out2.c`——那是旧编译器的习惯；现在的编译器把中间 C 写在 `_build_tmp/<产物名>_<n>.c`。

两处都修了，命令现在是通的。这也是本节最想让你记住的东西：**"命令坏了"和"命令没被调到"看起来一模一样，区别只在于你有没有直接去敲那个 exe。**

这台编译器没有独立的 IR 文本，**中间 C 就是它的人类可读中间产物**。想做优化实验（常量折叠、死代码消除），在生成 C 那一层动手成本最低，改坏了直接 `impor run` 用解释器对拍。

### 16.4 自举：用自己写自己

这个项目最有意思的部分是自举：`imporc.exe` 是一个原生 C 编译器，它的目标是用 Impor 自己实现 Impor 的编译链。

配套的硬约束是"只能用 .impor"——不能偷偷调用 Python 补一段逻辑，也不能拿 JS 写个绑定糊过去。这条约束逼出了 `std.bytes`（纯 Impor 的字节编解码）、`std.ui`（WebView2 管道驱动 DOM）这类模块，也逼出了"FFI 直接调系统 DLL 发任意二进制"的能力。

自举的验证方式是 conformance 测试集：四百多个 `.impor` 用例、两千多条断言，逐条比对解释器与各后端的结果。自举进度写在 `docs/` 下的进度文档里，测什么、还没测什么，都记着。

想自己跑一遍，按这条路径走（5.17.2 本机实测，每一步都有可验收的产物）：

1. 重建只有一个入口：`python bootstrap/build_with_python.py --install`。旧文档里写的 `bootstrap/imporc_seed_v214.exe` 不在仓库里，照它跑第一步就会找不到文件。
2. 装完看两件事：`impor/imporc.exe` 的字节数变了（5.17.2 那次从 1,037,824 降到 747,520，因为新编译器本身更小），`imporc version` 报的版号与源码首行的版本注释一致。重建前先把旧件留一份（本机存成 `bootstrap/imporc_prev5171.exe`），回滚就是把它改回 `imporc.exe`。
3. 三代比对，这才是自举的判据。让 A 编出 `out2.c`，用 gcc 编成 B；B 再编同一份种子，得到 C 的 `out2.c`；C 再编一次得到 D。要求是 **A 与 C 的 SHA256 相同、C 与 D 的 SHA256 相同**。只看"能跑"没有意义——自举成立的定义是"自己编自己，字节不变"。
4. 两个环境坑，踩过就忘不掉：`bootstrap/selfhost_check.py` 不设 `IMPOR_GCC` 会直接报"找不到 64 位 gcc"；PowerShell 里直接调 gcc 会**静默失败**——返回 1、没有任何输出、连 `tiny.c` 都编不出 exe，真实原因是 gcc 找不到自己的 `cc1`/`as`/`ld`，要先把 `C:\Program Files (x86)\Dev-Cpp\MinGW64\bin` 加进 PATH。`bootstrap/cc64.bat` 用 `where gcc` 找编译器，不受这个影响。
5. 全链跑一次要几分钟，一次性跑很容易在中途被打断（本机的会话两分钟就会掐长任务）。稳妥的做法是按代拆步：先让 A 出 `out2.c`，再单独 gcc，再单独 B 出 C，每步落盘，最后统一比对 SHA256。中断不会让你丢掉已经算出来的那几代。

本机这一轮的三代 SHA256 一致记录写在 `docs/imporc-自举编译器边界.md` 里，包括每一代的字节数。那份文档还有一个好处：它把 imporc **不认识**的语法列成了表（中文标识符、`interface`、字面量下标、求值顺序），跟 14.4 节那张表是同一份证据。

> **小剧场 · 第一次字节不变**
> 老解：你别看它跑通了，跑通不算数。
> 我：那看什么？
> 老解：看 A 和 C 的 SHA256。一样，才算它会写自己。
> 我：（对了两分钟）……一样。
> 老解：那就行了。剩下的只是让它别再忘。

自举这件事的浪漫之处在于：**它没有"差不多"**。差一个字节，就是不会。

### 16.5 两道门禁与一张矩阵

改语言最怕的不是写错，是"以为没写错"。这个项目用三个东西防这件事：

`docs/CAPABILITIES.md` 是能力矩阵，每个后端 × 每个特性一个格子，标"支持/明确拒绝/算错了"。

`tools/capability_gate.py --check` 用十个探针跑三个后端，任一格与矩阵不符就失败。

`tools/bench_gate.py --check` 跑四个基准两种口径，超基线 30% 或输出不符就失败。

矩阵是"承诺"，门禁是"验证承诺"。两者分离的好处是：你可以先改矩阵再改实现，但改完必须让门禁通过。

### 16.6 给语言加一个特性的完整流程

假设你要加一个 `repeat...until` 循环。按这个顺序做，返工最少。

一、在 `lexer.py` 确认关键字归属。如果 `until` 已经是保留字（实测它就是，报 `E2099 已保留`），你要决定是启用它还是新增一个软关键字。软关键字的成本低得多。

二、在 `parser.py` 加语法分支，产出新的 AST 节点。这一步只做"能不能解析"。

三、在 `ast_nodes.py` 定义节点结构，字段写全，因为后面每个后端都要读它。

四、在 `interpreter.py` 实现语义。这是唯一的语义定义，先让它跑对。

五、在 `typecheck.py` / `semantic.py` 补检查。新节点如果不处理，静态检查会漏掉它。

六、逐后端实现或明确拒绝：`ctrans.py`（C 后端）、`nvm.py`（字节码）、`native64.py`（机器码）、`wasm.py`。做不到就在 `cabi`/后端里抛 `BackendError`，绝不允许"编过去了但算错"。

七、更新 `docs/CAPABILITIES.json` 与矩阵，跑两个门禁。

八、补 conformance 用例、补 `syntax_ref.py` 的语法说明（这样 语法条目表 能查到）、补文档与 CHANGELOG。

写到这里你会发现：加一个特性，写实现只占三成时间，剩下七成是让它"在所有后端都不撒谎"。这就是这个项目的核心工程观。

### 16.7 停下来，聊两句

**作者独白：** 我第一次改解释器，只动了三行，跑测试红了七条。其中一条是 C 后端的对拍没过——解释器改了，产物没跟上。那次之后我才真的理解"一个特性要过所有后端"这句话在说什么。

**问：** 八十多个文件，从哪读起？

**答：** 别按目录读，按"一条语句的一生"读：词法、语法、语义、执行。四个文件看懂了，剩下的都是外挂。

**问：** 改坏了怎么知道？

**答：** 跑门禁。`bench_gate` 看性能，`capability_gate` 看能力矩阵。两道门禁都绿，才算没退步。

**问：** 一定要读源码才能算精通吗？

**答：** 不一定。但想改这门语言，只能从这一步开始，没有捷径。

### 16.8 过关标准

1. 说出 `print(1 + 2)` 从源码到输出经过的四个阶段，以及每阶段出什么错。
2. 用 `impor ir --stats` 看一个十行函数，说出指令数的量级。
3. 在矩阵里找到 `native64` 那一列，说出它明确拒绝的三类特性。
4. 写出"加一个特性"的八步清单，并指出哪一步最容易被跳过（第五步）。


> **三分钟挑战 · 第 16 章**
> 凭什么说「自举成功了」？四个字。
> 答案和为什么在附录 G。


> **★ 彩蛋 · 第 16 章**
> `100_eval_order` 这个用例，至今在自举那一条路上还是红的。作者知道，没藏。

这章做完了？去网页版判「第 16 章」那五道题——同一批题，判完盖章。

## 17 三个实战项目

> **事故速报 · 第 17 章**
> 他的 todo 工具在自己电脑上好好的。
> 发给同学，双击，屏幕一闪，什么都没有——连报错都来不及看。

**前置**　第 16 章　｜　**约**　90 分钟　｜　**学完能**　交出三个能跑的程序：待办清单、成绩报告、词频统计


### 事件：上线第一天收到五个 bug

待办工具做完，我信心十足地发给了三个人。

第一天结束，收到五条反馈。

第一条：什么都没输入直接回车，程序崩了。
第二条：数据文件名写成了相对路径，他在另一个目录双击，程序新建了一个空文件，之前的待办全"消失"了。
第三条：待办里有一条写的是中文，第二次读出来变成了乱码。
第四条：同一条待办加了两遍，删的时候一次只删掉一条，他以为没生效。
第五条：删一条不存在的待办，程序报错退出。

五条里没有一条是"功能想错了"。全是我没想到的"实际用法"。

小满后来说："你这不叫 bug 多，你这叫从没让别人用过。"

那五个问题后来成了这一章的三条交付标准：输入写错不崩、空数据能跑、换个目录还能用。

前面十七章都是零件。这一章把零件拼成三个能拿出去用的东西：一个命令行待办工具、一个成绩统计报告程序、一个词频统计器。

三个项目的难度是递进的：第一个解决"命令怎么分派"，第二个解决"数据怎么组织"，第三个解决"字符串怎么拆"。三个都用前面的知识，没有新技术——这正是它们的意义：证明你已经会了。

### 17.1 待办清单：把脚本变成命令行工具

目标：一个能增、删、列的待办程序，数据存本地文件，靠命令行参数分派。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：todo.impor</span>
<span style="color:#9b2393;font-weight:600">var</span> 数据文件 = <span style="color:#0a7d3f">"todo.txt"</span>

<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#9b2393;font-weight:600">not</span> <span style="color:#0b7285">fileexists</span>(数据文件)
    <span style="color:#0b7285">filewrite</span>(数据文件, <span style="color:#0a7d3f">""</span>)

<span style="color:#9b2393;font-weight:600">var</span> 参数 = <span style="color:#0b7285">args</span>()
<span style="color:#9b2393;font-weight:600">var</span> 命令 = <span style="color:#0a7d3f">"list"</span>
<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">len</span>(参数) &gt; <span style="color:#b25000">0</span>
    命令 = 参数[<span style="color:#b25000">0</span>]

<span style="color:#9b2393;font-weight:600">if</span> 命令 == <span style="color:#0a7d3f">"add"</span>
    <span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">len</span>(参数) &lt; <span style="color:#b25000">2</span>
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"用法: impor run todo.impor add 内容"</span>)
        <span style="color:#9b2393;font-weight:600">exit</span>(<span style="color:#b25000">1</span>)
    <span style="color:#0b7285">writeln</span>(数据文件, 参数[<span style="color:#b25000">1</span>])
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"已添加:"</span>, 参数[<span style="color:#b25000">1</span>])

<span style="color:#9b2393;font-weight:600">if</span> 命令 == <span style="color:#0a7d3f">"done"</span>
    <span style="color:#9b2393;font-weight:600">var</span> 全部 = <span style="color:#0b7285">filelines</span>(数据文件)
    <span style="color:#9b2393;font-weight:600">var</span> 号码 = <span style="color:#0b7285">to_num</span>(参数[<span style="color:#b25000">1</span>]) - <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">var</span> 保留 = []
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(全部))
        <span style="color:#9b2393;font-weight:600">if</span> i != 号码
            <span style="color:#0b7285">arrappend</span>(保留, 全部[i])
    <span style="color:#0b7285">filewrite</span>(数据文件, <span style="color:#0b7285">strjoin</span>(保留, <span style="color:#0a7d3f">"\n"</span>))
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"已完成第"</span>, 参数[<span style="color:#b25000">1</span>], <span style="color:#0a7d3f">"项"</span>)

<span style="color:#9b2393;font-weight:600">var</span> 清单 = <span style="color:#0b7285">filelines</span>(数据文件)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"待办"</span>, <span style="color:#0b7285">len</span>(清单), <span style="color:#0a7d3f">"项"</span>)
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(清单))
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">" "</span>, i + <span style="color:#b25000">1</span>, 清单[i])</code></pre>

实际会话（连续执行五条命令的真实输出）：

```
impor run todo.impor add 买牛奶
已添加: 买牛奶
待办 1 项
  1 买牛奶

impor run todo.impor add 写作业
已添加: 写作业
待办 2 项
  1 买牛奶
  2 写作业

impor run todo.impor done 1
已完成第 1 项
待办 1 项
  1 写作业
```

这段代码里有四个可直接复用的模式：`args()` 取参数、`fileexists` 做首次初始化、`writeln` 追加、`filelines` + 构造新列表实现删除。末尾统一列一遍清单，是为了每次操作后都看到当前状态，属于"顺手的状态反馈"。

### 17.2 成绩报告：CSV、统计、排行

目标：读一份 CSV，算总分与平均，按总分排名，顺便算各科平均分，最后落盘一份报告。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：成绩报告.impor</span>
<span style="color:#9b2393;font-weight:600">use</span> std.text
<span style="color:#9b2393;font-weight:600">use</span> std.mathx
<span style="color:#9b2393;font-weight:600">use</span> std.stats
<span style="color:#9b2393;font-weight:600">import</span> std.csv <span style="color:#9b2393;font-weight:600">as</span> csv

<span style="color:#9b2393;font-weight:600">var</span> 原始 = <span style="color:#0a7d3f">"姓名,语文,数学,英语\n小明,88,95,79\n小红,92,81,96\n小刚,70,64,88\n"</span>

<span style="color:#8a949e;font-style:italic">// 1. 解析成字典列表</span>
<span style="color:#9b2393;font-weight:600">var</span> 行 = split(<span style="color:#0b7285">trim</span>(原始), <span style="color:#0a7d3f">"\n"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 表头 = csv.parse_line(行[<span style="color:#b25000">0</span>])
<span style="color:#9b2393;font-weight:600">var</span> 记录 = []
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(行))
    <span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">trim</span>(行[i]) == <span style="color:#0a7d3f">""</span>
        <span style="color:#9b2393;font-weight:600">continue</span>
    <span style="color:#9b2393;font-weight:600">var</span> 格 = csv.parse_line(行[i])
    <span style="color:#9b2393;font-weight:600">var</span> 人 = {<span style="color:#0a7d3f">"姓名"</span>: 格[<span style="color:#b25000">0</span>]}
    <span style="color:#9b2393;font-weight:600">for</span> j <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(表头))
        人[表头[j]] = <span style="color:#0b7285">to_num</span>(格[j])
    <span style="color:#0b7285">arrappend</span>(记录, 人)

<span style="color:#8a949e;font-style:italic">// 2. 算总分与平均</span>
<span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> 记录
    <span style="color:#9b2393;font-weight:600">var</span> 总 = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">for</span> j <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(表头))
        总 += 人[表头[j]]
    人[<span style="color:#0a7d3f">"总分"</span>] = 总
    人[<span style="color:#0a7d3f">"平均"</span>] = <span style="color:#0b7285">round</span>(总 / <span style="color:#b25000">3.0</span> * <span style="color:#b25000">10</span>) / <span style="color:#b25000">10</span>

<span style="color:#8a949e;font-style:italic">// 3. 排名：自己写插入排序，按总分从高到低</span>
<span style="color:#9b2393;font-weight:600">def</span> 按总分排(表)
    <span style="color:#9b2393;font-weight:600">var</span> 结果 = []
    <span style="color:#9b2393;font-weight:600">for</span> x <span style="color:#9b2393;font-weight:600">in</span> 表
        <span style="color:#9b2393;font-weight:600">var</span> 位 = <span style="color:#0b7285">len</span>(结果)
        <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(结果))
            <span style="color:#9b2393;font-weight:600">if</span> x[<span style="color:#0a7d3f">"总分"</span>] &gt; 结果[i][<span style="color:#0a7d3f">"总分"</span>]
                <span style="color:#9b2393;font-weight:600">set</span> 位 = i
                <span style="color:#9b2393;font-weight:600">break</span>
        <span style="color:#9b2393;font-weight:600">set</span> 结果 = <span style="color:#0b7285">arrinsert</span>(结果, 位, x)
    <span style="color:#9b2393;font-weight:600">return</span> 结果

<span style="color:#9b2393;font-weight:600">var</span> 排行 = 按总分排(记录)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"== 排名 =="</span>)
<span style="color:#9b2393;font-weight:600">var</span> 名次 = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> 排行
    <span style="color:#0b7285">print</span>(名次, 人[<span style="color:#0a7d3f">"姓名"</span>], 人[<span style="color:#0a7d3f">"总分"</span>], 人[<span style="color:#0a7d3f">"平均"</span>])
    名次 += <span style="color:#b25000">1</span>

<span style="color:#8a949e;font-style:italic">// 4. 各科平均</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"== 各科平均 =="</span>)
<span style="color:#9b2393;font-weight:600">for</span> j <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(表头))
    <span style="color:#9b2393;font-weight:600">var</span> 科目 = 表头[j]
    <span style="color:#9b2393;font-weight:600">var</span> 列 = []
    <span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> 记录
        <span style="color:#0b7285">arrappend</span>(列, 人[科目])
    <span style="color:#0b7285">print</span>(科目, mean(列))

<span style="color:#8a949e;font-style:italic">// 5. 落盘</span>
<span style="color:#9b2393;font-weight:600">var</span> 报告 = <span style="color:#0a7d3f">"姓名\t总分\t平均\n"</span>
<span style="color:#9b2393;font-weight:600">for</span> 人 <span style="color:#9b2393;font-weight:600">in</span> 排行
    报告 = 报告 + 人[<span style="color:#0a7d3f">"姓名"</span>] + <span style="color:#0a7d3f">"\t"</span> + <span style="color:#0b7285">to_str</span>(人[<span style="color:#0a7d3f">"总分"</span>]) + <span style="color:#0a7d3f">"\t"</span> + <span style="color:#0b7285">to_str</span>(人[<span style="color:#0a7d3f">"平均"</span>]) + <span style="color:#0a7d3f">"\n"</span>
<span style="color:#0b7285">filewrite</span>(<span style="color:#0a7d3f">"成绩报告.txt"</span>, 报告)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"已写入 成绩报告.txt，字节数:"</span>, <span style="color:#0b7285">filesize</span>(<span style="color:#0a7d3f">"成绩报告.txt"</span>))</code></pre>

真实输出：

```
== 排名 ==
1 小红 269 89.7
2 小明 262 87.3
3 小刚 222 74.0
== 各科平均 ==
语文 83.33333333333333
数学 80.0
英语 87.66666666666667
已写入 成绩报告.txt，字节数: 81
```

这一节有两处写法要专门说。

第一，**排名没有函数可用**。`std.sort` 的 `sort_by` 调不动（报 E1099），所以第 3 步改成手写插入排序：每读一个人，就在已排好的结果里找第一个"总分比我低"的位置插进去。三十行不到，比等库修好快。

第二，`round(总 / 3.0 * 10) / 10` 是"保留一位小数"的通用写法：先乘十取整再除十，比格式化字符串省事。各科平均故意没 round，让你看到 `mean` 的原始行为：`83.33333333333333`，落盘或展示前同样该收一下。字节数在不同机器上会有几字节的出入（换行风格不同），别拿它当断言。

### 17.3 词频统计：字典与排序的组合

目标：切词、计数、按次数排行。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：词频.impor</span>
<span style="color:#9b2393;font-weight:600">use</span> std.sort

<span style="color:#9b2393;font-weight:600">var</span> 文本 = <span style="color:#0a7d3f">"苹果 香蕉 苹果 橘子 苹果 香蕉"</span>

<span style="color:#8a949e;font-style:italic">// 1. 按空格切词</span>
<span style="color:#9b2393;font-weight:600">var</span> 词表 = []
<span style="color:#9b2393;font-weight:600">var</span> 当前 = <span style="color:#0a7d3f">""</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#0b7285">len</span>(文本))
    <span style="color:#9b2393;font-weight:600">var</span> 字 = 文本[i]
    <span style="color:#9b2393;font-weight:600">if</span> 字 == <span style="color:#0a7d3f">" "</span>
        <span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">len</span>(当前) &gt; <span style="color:#b25000">0</span>
            <span style="color:#0b7285">arrappend</span>(词表, 当前)
        当前 = <span style="color:#0a7d3f">""</span>
    <span style="color:#9b2393;font-weight:600">else</span>
        当前 = 当前 + 字
<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#0b7285">len</span>(当前) &gt; <span style="color:#b25000">0</span>
    <span style="color:#0b7285">arrappend</span>(词表, 当前)

<span style="color:#8a949e;font-style:italic">// 2. 计数</span>
<span style="color:#9b2393;font-weight:600">var</span> 计数 = {}
<span style="color:#9b2393;font-weight:600">for</span> 词 <span style="color:#9b2393;font-weight:600">in</span> 词表
    计数[词] = 计数.get(词, <span style="color:#b25000">0</span>) + <span style="color:#b25000">1</span>

<span style="color:#8a949e;font-style:italic">// 3. 转成条目列表并按次数降序</span>
<span style="color:#9b2393;font-weight:600">var</span> 条目 = []
<span style="color:#9b2393;font-weight:600">for</span> 词 <span style="color:#9b2393;font-weight:600">in</span> 计数.keys()
    <span style="color:#0b7285">arrappend</span>(条目, {<span style="color:#0a7d3f">"词"</span>: 词, <span style="color:#0a7d3f">"次数"</span>: 计数[词]})
<span style="color:#9b2393;font-weight:600">var</span> 排行 = sort_by(条目, lambda (a, b): a[<span style="color:#0a7d3f">"次数"</span>] &gt; b[<span style="color:#0a7d3f">"次数"</span>])

<span style="color:#8a949e;font-style:italic">// 4. 输出</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"共"</span>, <span style="color:#0b7285">len</span>(词表), <span style="color:#0a7d3f">"个词，"</span>, <span style="color:#0b7285">len</span>(计数), <span style="color:#0a7d3f">"种"</span>)
<span style="color:#9b2393;font-weight:600">for</span> e <span style="color:#9b2393;font-weight:600">in</span> 排行
    <span style="color:#0b7285">print</span>(e[<span style="color:#0a7d3f">"次数"</span>], e[<span style="color:#0a7d3f">"词"</span>])</code></pre>

真实输出：

```
共 6 个词， 3 种
3 苹果
2 香蕉
1 橘子
```

三处值得注意。第一，`计数[词] = 计数.get(词, 0) + 1` 是计数的标准写法，直接 `+=` 会在第一次遇到新词时报错。第二，字典遍历给的是键，要拿次数还得下标一次，所以先转成"条目列表"再排序更顺手。第三，中文按字符切分，一个汉字就是一个词，如果要按词切，得换一套分词规则——这是语言之外的问题。

### 17.4 打包成可执行文件

三个项目都能直接编成 exe：

```
impor build todo.impor -o todo.exe
impor build 成绩报告.impor -o 成绩报告.exe
```

注意第二条：输出文件名含中文时，某些工具链处理路径会有问题，稳妥的做法是用英文名，或者在 `--target win64` 下用 gcc 编。

打包之后，参数照旧可用：

```
todo.exe add 买牛奶
```

这就是"脚本"和"工具"的区别：前者要环境，后者只要能双击。

### 17.5 三个项目的共同结构

把三段代码放在一起看，会发现同一个骨架反复出现：

读输入（参数或文件）、解析成结构化数据（列表、字典）、做计算（循环、统计、排序）、按格式输出（打印或落盘）。

这个骨架能覆盖绝大多数"小工具"需求。真正把新手和熟练者区分开的，不是会不会写循环，而是三件事：输入不合法时怎么办（校验）、数据为空时怎么办（边界）、算完怎么验证（测试）。下一章的清单就是围绕这三件事。

### 17.6 停下来，聊两句

**作者独白：** 待办程序第一版把数据文件路径写成了绝对路径，在我机器上跑得很好。换台电脑一打开，它老老实实地新建了一个空文件，把之前的待办全"丢"了。数据没丢，是我把路径当成了事实。

**问：** 三个项目必须全做吗？

**答：** 至少做完一个，做到别人能用。做三个半成品，不如一个能让你同学真的拿来记作业的东西。

**问：** 怎么算"做完了"？

**答：** 三条：输入写错不崩，空数据能跑，换个目录还能用。三条都过，就是能交付。

**问：** 打包成 exe 后为什么找不到文件了？

**答：** 相对路径是相对"运行时所在目录"，不是脚本目录。双击运行时工作目录变了，路径就飞了。

### 17.7 过关标准

1. 给待办程序加一个 `clear` 命令，清空所有待办并提示条数。
2. 给成绩报告加一个"单科不及格名单"输出。
3. 词频程序改成从文件读文本，并只输出前 10 名。
4. 把任意一个项目打包成 exe，在别的目录下双击运行，确认它找不到相对路径的文件——然后修正。


> **三分钟挑战 · 第 17 章**
> 三个实战项目分别练的是什么能力？一句话一个。
> 答案和为什么在附录 G。


> **彩蛋 · 第 17 章**
> 三个实战项目长得一模一样：读入、处理、输出。不是偷懒，是这类程序本来就这样。

这章做完了？去网页版判「第 17 章」那五道题——同一批题，判完盖章。

## 18 精通者的自检清单

> **事故速报 · 第 18 章**
> 他觉得自己全会了，直到有人问他：GC 到底什么时候跑。
> 他张了张嘴，说出了一句「大概……需要的时候吧」。

**前置**　第 17 章　｜　**约**　40 分钟　｜　**学完能**　用那 20 条给自己打分，并且知道差的是哪一条


### 事件：给学弟讲 div

有个学弟来问："`div(7, 2)` 和 `7 / 2` 有什么区别？"

我张口就说："一个取整，一个带小数。"

他接着问："那 `div(-7, 2)` 呢？"

我说："-3。"

说完自己愣了一下。回去跑了一遍，屏幕上是 `-4`。

我一直以为我懂这一条，因为我在书里写过它。写和讲是两件事：写的时候可以查，讲的时候只能靠脑子里的东西。

那一刻我理解了这个清单的用法。它不是考试，是一面镜子——照出来的不是我"学没学过"，而是我"能不能不看任何东西就说对"。

后来我把二十条抄在纸上，隔一周自己回答一遍。第一遍有六条答不上，第二次剩三条，第三次才全绿。

"精通"不是一个证书，是一个能自我验证的状态。

下面二十条就是验证工具，按能力层级排列。它们的共同点是不需要别人打分——你自己就能判断"是"或"不是"，而且判断结果骗不了人。答"是"的条目越少，越说明下一步该补哪里。

语法层（1 到 6）

1. 能不看文档写出变量声明、条件、三种循环、函数、类的完整样例。
2. 知道 `div` 与 `/` 的区别，知道 `%` 对负数的行为。
3. 知道哪些容器函数改原表、哪些返回新表。
4. 知道没有默认参数、没有 `++`、字符串没有方法，并知道替代写法。
5. 能一眼看出 `use` 与 `import as` 的区别，并选对。
6. 能用 `match` 替代一长串 `if 变量 == 值`。

工程层（7 到 12）

7. 每个模块都有 `export`，只暴露该暴露的。
8. 异常只用来中断流程，能处理的错误用返回值。
9. 有测试文件，用 `expect` 覆盖主要分支，而不是靠手点。
10. 提交前跑 `check`、`lint`、`fmt` 三条命令。
11. 项目有 `impor.toml` 和锁文件，别人能一次装出同样的依赖。
12. 文件名、函数名、变量名一致且可读，中文标识符用得克制。

性能与调试（13 到 16）

13. 知道四种执行方式的适用场景，能说清为什么纯计算多线程不快。
14. 能用 `t.ms()` 测出热点，而不是凭感觉优化。
15. 会用调试器断点或 `IMPOR_DEBUG=1` 定位，而不是到处插 `print`。
16. 知道哪些数据规模下 `std.sort` 会拖后腿，以及换什么。

语言层（17 到 20）

17. 能读懂 `lexer → parser → AST → interpreter` 这条链，并指出三类错误各自的来源。
18. 能用 `ir` 打印中间表示，解释一条语句被降成了什么。
19. 知道能力矩阵和两道门禁在防什么。
20. 能按八步流程给语言加一个特性，并让它通过门禁。

如果第 17 到 20 条还答不上，说明你缺的不是语法，而是"从使用者视角切换到实现者视角"的那一步。补的办法很具体：挑一个你已经会用的内建函数（比如 `arrsort`），从 `builtin_manifest.py` 找到它的名字，一路追到实现，看它怎么被注册、怎么被调用、在 C 后端里对应什么。追完一个，整条链就通了。

### 写在这里的话

**作者独白：** 写这本书的最后一章时，我回头看了看自己的第一批代码，几乎每一行都在犯这本书里写的错。那时候没人告诉我这些，我靠的是一次次"咦，怎么不对"。如果这本书能让你少走其中一半的弯路，它就值得写。

**问：** 清单二十条全答"是"之后，学什么？

**答：** 学怎么让别人的代码跑在你的语言上。找一个你常用的 Python 小工具，试着用 Impor 重写它。写不动的部分，就是这门语言下一个该长出来的东西。

**问：** 我能不能自己也写一份教程？

**答：** 写。教是最好的复习，而且你会发现，很多你以为懂了的地方，一开口就露馅。

你遇到的每一个"文档说行、实际不行"，都不是你的错，是这个语言还没长大。而这些坑之所以能被写进书里，是因为有人真的一行行跑过了。

所以下一步不是"再多读几遍教程"，是去挑一个你早就想吐槽的地方，动手改它。改坏了没关系，`git` 会救你；改对了，那门语言就往前走了一小步。

到那时你会发现：写这本书的过程，和读书的过程，其实是同一件事。


> **三分钟挑战 · 第 18 章**
> 五轴路线图里，system tier 的 fib 性能门槛是 C 的多少倍？那是目标还是现状？
> 答案和为什么在附录 G。


> **彩蛋 · 第 18 章**
> 二十条自检清单，第 1 到 16 条考「会不会用」，第 17 到 20 条考「能不能改」。

这章做完了？去网页版判「第 18 章」那五道题——同一批题，判完盖章。

## 19 把程序交给别人

> **事故速报 · 第 19 章**
> 他把 exe 发给同学，附了一句「双击就行」。
> 同学回他一张截图：Windows 已保护你的电脑。

**前置**　第 18 章　｜　**约**　40 分钟　｜　**学完能**　打一个别人电脑上双击就能跑的 exe，不再问对方有没有 Python


书里到现在为止的所有代码，都跑在你自己的电脑上。你自己的电脑上装着 Python、装着 Impor、装着 tcc 和 gcc，所以什么都顺手。

但交付那天不是这样。对方可能只有一台干净的 Windows，可能连 Python 都没装过。你把 `.impor` 文件发过去，他双击，跳出一个"选择打开方式"的窗口——那一刻，你写的所有东西都等于不存在。

这一章只解决一个问题：**在对方什么都没装的电脑上，怎么让程序跑起来。**

### 事件：机房那台电脑

信息课自由上机，小满把写好的成绩统计脚本拷进 U 盘，插到机房电脑上，双击。

弹窗问"你要如何打开这个文件"。

她选了记事本，看到一屏代码，以为坏了。老周过来看了一眼："文件没坏，是那台电脑不认识它。"

"那我装一个？"小满问，"装什么？"

老周说："先别急着装。你想想，你要给他的到底是什么——是源码，还是一个能双击的东西？"

小满愣了两秒。她一直以为"交付"就是把文件复制过去。

那天她的脚本最后是这么解决的：在教室电脑上编译成 exe，86 KB，拷进 U 盘，插到机房电脑上直接双击就能跑。机房电脑有没有 Python 已经不重要了。

### 19.1 先分清三件事，再选方案

交付失败，八成不是因为技术，是因为一开始没分清这三件事：对方有没有 Python、你要给源码还是成品、他以后还要不要改。

| 你想要的 | 该用的办法 | 对方需要什么 |
|---|---|---|
| 他只要结果，不需要看代码 | 编译成 exe | 什么都不需要 |
| 他要能自己改、自己跑 | 便携版 exe 或单文件 pyz | 便携版不需要 Python；pyz 需要 Python |
| 你的项目本来就是 Python 的，想顺手用 Impor 写规则 | 嵌入式调用 | 你的项目环境 |

下面四种方案，从"最彻底"到"最灵活"排。

### 19.2 方案一：编译成 exe

这是唯一一个"对方电脑上什么都没有也能跑"的方案。

```
impor build 成绩统计.impor -o 成绩统计.exe
```

一个真实的小脚本，编译结果是这样的：

```
构建成功：成绩统计.exe
  大小：126.5 KB（129536 字节）
  耗时：5.49s（转译 0.41s / gcc.exe -O3 4.57s）
  编译器：gcc.exe -O3
  后端：数值快路径（64 位整数，溢出报 E1012 并中止）
  优化：-O3 + -flto
  运行：不依赖 Python，可直接分发 exe。
```

126 KB。这个数字值得记住：它比一张手机照片还小，比 Python 解释器小三个数量级。原理不神秘——Impor 先把源码翻成 C，再交给 gcc 编译，最后得到的是普通的 Windows 程序，跟 Impor 本身已经没有关系了。

有两点必须提前知道，否则交付当天会翻车：

- 编译需要本机有 gcc 或 tcc。你的电脑上有，别人的电脑上不需要有——因为编出来的 exe 不需要编译器。
- 不是所有语法都能落到原生。字符串、容器、类、模块这些内容，原生后端可能编不了，会退回解释器执行。加 `-v` 能看到它到底走了哪条路。所以"能编译"不等于"编译出来一定比解释快"，具体要比，还得看第 14 章的实测方法。

### 19.3 方案二：便携版 exe，对方没有 Python

如果对方要的是"源码 + 能跑"，而不是一个 exe，那就给他一个自带 Python 的 Impor。

> **原生版起**：`ImporPortable.exe` 已随 CPython 一起下架。这一节留作方法记录——"把运行时塞进一个 exe"这个思路在换掉宿主之后仍然成立，只是现在塞的是 `imporc` 和 `tcc`，不再是 Python。

仓库里当时有个 `ImporPortable.exe`，13.5 MB，里面塞了一整个 Python 运行时：

```
ImporPortable.exe run 成绩统计.impor
ImporPortable.exe 成绩统计.impor
```

第二行也能跑。为什么？因为命令行入口里有一条兜底规则：如果第一个参数是个 `.impor` 文件，就自动当成 `run` 处理。这条规则在 `impor/cli.py` 的分发函数里，第 4284 行附近，一会儿第 20 章还会回到这里。

13.5 MB 换来的东西很实在：对方双击就能跑，不用装 Python，不用配 PATH，不用管环境变量。代价是启动慢一秒多——因为它每次都要把自己解包到临时目录。

### 19.4 方案三：单文件 pyz，对方有 Python 但没装 Impor

如果对方是个会敲命令的人，只是没装 Impor，那没必要给他 13.5 MB。

> **原生版起**：`impor.pyz` 随 CPython 一起下架，安装器里已经不提供。这一节留作原理记录——它讲的"zip 里没有真实路径"这个坑，打包任何语言都成立。

`dist/impor.pyz` 当时只有 1.9 MB，一个文件，一条命令：

```
python impor.pyz 成绩统计.impor
python impor.pyz build 成绩统计.impor -o 成绩统计.exe
python impor.pyz repl
```

这里有个坑，值得单独说，因为它正好解释了"为什么不能直接把包压成 zip 就完事"。

第一次我把整个 `impor` 包压进 pyz，`print` 能跑，`version` 却报 4.5.0，`use std.text` 直接说模块找不到。原因很朴素：zip 里的文件没有真实路径，而标准库、tcc 编译器这些东西是要按路径去磁盘上找的。压缩包能装代码，装不了"按路径取文件"这件事。

最后的做法是：首次运行时，把运行时解压到 `%LOCALAPPDATA%\Impor免安装\5.17.0`，之后直接复用。所以第二次启动是秒开的，而且标准库、C 后端、`build` 全都正常——实测用 pyz 编出来的 exe 同样是 126 KB，双击能跑。

### 19.5 方案四：嵌进你自己的 Python 程序

有时候对方不是"用户"，而是你自己的另一个程序。

比如你有个 Python 写的批处理工具，想让用户用 Impor 写规则文件。这时候最合适的不是 exe，也不是 pyz，而是在 Python 里直接调：

```python
from run_impor import run_impor

run_impor("规则.impor")
```

它背后只有三行是真正干活的：

```python
from impor import Interpreter, parse_source

ast = parse_source(src, path)          # 源码 → 语法树
interp = Interpreter(log_cb=print, argv=[], filename=path)
interp.run(ast)                        # 语法树 → 执行
```

`parse_source` 和 `Interpreter` 都是 `impor` 包公开导出的名字，不是内部实现。这意味着你可以：把 Impor 当规则引擎、当配置脚本、当插件语言，而主程序继续用 Python。

代价也要说清楚：这条路要求对方机器上有 Python 和 impor 包，它省掉的是"学一门新语言写插件"的成本，不是"部署"的成本。

### 19.6 让他双击就能跑

到这一步，程序能跑了，但每次还要打开命令行。想让双击生效，得把 `.impor` 关联到一个程序上。

这件事在 Windows 上是往注册表写一条记录，位置在 `HKEY_CURRENT_USER\Software\Classes`，不需要管理员权限：

```
HKCU\Software\Classes\.impor            → ImporScript
HKCU\Software\Classes\ImporScript\shell\open\command
    = "...\ImporPortable.exe" run "%1"
```

写完 `assoc` 不用刷新，双击就生效。想撤销，把 `.impor` 那一项删掉即可。

两点提醒。第一，关联的是**你自己电脑**上的行为，别人电脑上不会跟着生效，所以交付时该给 exe 还是给 exe。第二，如果以后把 Impor 目录搬了家，这条关联会指向一个不存在的路径，双击就变成一个静默的失败——搬家之后记得重写一次。

### 19.7 交付前的六项检查

这一张表建议抄下来，每次交付前过一遍。前三条是技术，后三条是教训。

| 检查 | 怎么查 | 不查会怎样 |
|---|---|---|
| 目标机有没有 Python | 问一句，或者直接给 exe | 双击没反应，对方以为文件坏了 |
| 程序用没用标准库 | `use std.` 开了几个 | 只拷 .impor 过去，报 E1015 找不到模块 |
| 路径是相对还是绝对 | 搜一下代码里的盘符 | 换台电脑全崩 |
| 输出文件写在哪 | 用相对路径或当前目录 | 对方桌面上多出一堆文件，或者没权限写 |
| 中文编码 | 确认 UTF-8，控制台 65001 | 输出一片乱码，功能其实是对的 |
| 有没有夹带私人文件 | 看一眼目录 | 把测试用的名单、成绩一起发出去 |

第三条最容易被忽略。自己电脑上跑得好好的程序，换台机器就报错，九成是因为代码里写死了 `C:\Users\你的名字\...`。写的时候用相对路径，或者用 `args()` 接参数，就不会有这个问题。

### 停下来，聊两句

**作者独白：** 我第一次交付程序，是把整个项目文件夹压缩发过去的，里面还有 `.impor-cache`、`testout.txt`、一堆临时 exe。对方解压后问我："我该双击哪一个？"我答不上来。后来我学到的规矩是：交付物的目录里，只能有一个能双击的东西，其余的都该在文档里。

**问：** 为什么不干脆都编译成 exe，省事？

**答：** 因为编译有边界。字符串、容器、类、模块这些，原生后端不一定接得住，复杂脚本编不过去就只能退回解释器。所以先问清楚"对方要成品还是要能改的源码"，再选方案，别一上来就 build。

**问：** 13.5 MB 的便携版，会不会太重？

**答：** 看发给谁。发给不装 Python 的人，13.5 MB 是最省事的方案；发给会敲命令的人，1.9 MB 的 pyz 更合适。同一个程序，交付方式本来就该跟着人变。

**问：** 文件关联安全吗？

**答：** 它只影响你自己账号下的双击行为，不写系统目录、不需要管理员权限，删掉对应注册表项就恢复原样。真正要注意的是别把关联指向一个会移动的目录。


> **三分钟挑战 · 第 19 章**
> 发给别人的包里，版本号是从哪儿读来的？
> 答案和为什么在附录 G。


> **彩蛋 · 第 19 章**
> 单文件 pyz 第一次运行会解压到 `%LOCALAPPDATA%`。所以它第一次慢，第二次快。

这章做完了？去网页版判「第 19 章」那五道题——同一批题，判完盖章。

## 20 一个命令是怎么跑起来的

> **事故速报 · 第 20 章**
> `impor` 命令回了他一句「系统找不到指定的路径」。
> 他以为整个语言坏了，准备重装——其实只是目录联接悬空了。

**前置**　第 19 章　｜　**约**　50 分钟　｜　**学完能**　加出你自己的第 40 个子命令，并且知道它从哪一行开始跑


第 16 章讲了"一条语句的一生"：从字符到词、到树、到执行。这一章换个角度，讲"一个命令的一生"。

`impor run 成绩统计.impor`，你按下回车到看见结果，中间发生了什么？答案是一张字典、一层兜底、和三次错误分流。

### 事件：那句"未知命令"

老周让阿哲试试 `impor 成绩统计.impor`——不带 `run`。

阿哲敲完，屏幕上跳出结果，正常。

"为什么这样也行？"他问，"文档里明明写的是 `impor run 文件`。"

老周让他去源码里找答案。找了二十分钟，阿哲在 `cli.py` 里找到一行注释，大意是：如果第一个参数本身就是个 `.impor` 文件，那就相当于 `run`。

"所以不是巧合，是有人专门写了这条兜底。"阿哲说。

"对。"老周说，"命令行的每一条'竟然也行'，背后都有人写过一行代码。"

### 20.1 三个入口，一个函数

Impor 有至少三个入口，但它们最后都走进同一个函数：

| 你怎么启动 | 实际调用 |
|---|---|
| `impor run x.impor` | 找到 `impor_native.exe`，把参数原样递过去 |
| `python -m impor run x.impor` | 包的 `__main__.py`，转给 `impor.cli.main` |
| `ImporPortable.exe run x.impor` | 已下架（CPython 时代的打包入口） |
| `impor run x.impor`（pip 装过） | 控制台脚本，转给 `impor.cli.main` |

这件事本身就值得记一笔：**入口可以有很多个，入口逻辑只能有一份。** 如果每个入口各写一套参数解析，四个入口就会有四种行为，然后你就得写四份文档。

### 20.2 第 0 层：main 的三层兜底

`main` 函数短得不像话，但它决定了你看到的每一种"失败"长什么样：

```python
def main(argv=None):
    if argv is None:
        argv = sys.argv[1:]
    try:
        return _main_impl(argv)
    except ImporException as e:
        _err(_render_exc(e))
        return EXIT_RUNTIME
    except KeyboardInterrupt:
        _err("已中断（KeyboardInterrupt）")
        return 130
    except Exception as e:
        path = _crash(e, where="cli.main", extra={"argv": argv})
        _err(_render_exc(e))
        if path:
            _err("内部错误现场已写入 %s" % path)
        return EXIT_RUNTIME
```

三层，各管一类事：

- `ImporException`：Impor 自己的错，用户写错了。渲染成人话，退出码 1。
- `KeyboardInterrupt`：你按了 Ctrl+C。不算错误，退出码 130——这是 Unix 的老规矩，128 加上信号编号 2。
- 其他 `Exception`：解释器自己出问题了。这时候不只是报错，还会把现场写进崩溃日志，因为这类错误没法靠用户改代码解决。

**这三层的顺序不能换。** `ImporException` 必须排在 `Exception` 前面，否则用户错误会被当成内部错误，看到一堆调用栈。

### 20.3 第 1 层：一张命令表管 23 个子命令

真正干活的是 `_main_impl`。它做的第一件事不是分发，是**摘开关**：

```python
if "--" in argv:
    head, tail = argv[:argv.index("--")], argv[argv.index("--"):]
else:
    head, tail = argv, []

if "--strict-types" in head:
    os.environ["IMPOR_STRICT_TYPES"] = "1"
    head = [a for a in head if a != "--strict-types"]
```

第一次读到这段，你会觉得只是"删掉一个参数"。但它顺手解释了一个困扰过很多人的现象：**为什么 `--big` 写在文件名后面会静默失效。**

因为 `--` 之前的部分才是"给 Impor 的开关"，之后的部分原样交给脚本。你把 `--big` 写在文件名后面，它就被当作脚本自己的参数了，Impor 根本不会看它。于是你以为开了大整数模式，实际上没有，溢出照样报 E1012。（顺带说一句：原生版之后 `--big` 连写在前面也没用了——它是个幽灵开关，见 2.5 节。）

第二件事才是分发：

```python
handler = _COMMANDS.get(first)
if handler is not None:
    if any(a in ("-h", "--help") for a in argv[1:]):
        print(SUBCOMMAND_HELP.get(first, __doc__))
        return EXIT_OK
    return handler(argv[1:])

if first.endswith(".impor") or os.path.exists(first):
    return cmd_run(argv)
```

这一节写的时候 CLI 还是 Python 写的，`_COMMANDS` 是一张 Python 字典，从命令名映射到函数，当时一共 39 项。那 39 项里有一半是给作者自己用的门禁，你在书里几乎见不到。

5.17 换成 Impor 自写的原生 CLI 之后，命令表缩到 23 项。照着 `impor help` 的实跑输出抄，分组是这样的：

```
写代码：      new  fmt  lint  check-imports  check
跑代码：      run  build  compile  ir  repl  editor
验收与查询：  test  bench  teach  doc  explain  ast  tokens
工程：        pkg  native  doctor  version  help
```

`run-dbg`、`check-int`、`list-modules`、`reload`、`syntax`、`check-fmt`、`serve`、`wasm`、`vm`、`opt`、`mem`、`demo`、`env`、`migrate-cn`、`stability`、`release-check`、`sys-check`、`dap`、`lsp` 这些不在表里了。其中 LSP 和 DAP 不是消失，是搬了家：它们由编辑器那一侧单独启动，不走 `impor <子命令>`。

还有一层很容易被误读成"没有实现"：**包装器白名单**。`impor` 在 PATH 上是个 `.cmd`，它一度只在白名单命中时才把命令交给原生 CLI，其余全甩给旧 Python 链路。于是 `ir`、`compile --c`、`test`、`doc`、`ast`、`tokens` 表现为"命令不存在"。白名单已经删了。判断某个子命令到底存不存在，别看包装器，直接 `runtime\impor_native.exe <子命令>` 试——这是本节最实用的一句。

一张字典管理 39 个命令，好处是"加命令"变成"加一行"，坏处是——没有任何东西阻止你加第 40 个。所以后面才有 `doctor`、`release-check`、`conformance` 这些命令，它们是给自己的门禁，不是给用户的。

### 20.4 第 2 层：cmd_run 里的五步

进了 `cmd_run`，事情才真正开始。它大致做五件事，顺序很重要：

1. **读源码**，顺手拿下文件头部的声明（`head_skip`），因为报错时要能对准原始行号。
2. **词法 + 语法**，得到 AST。这一步失败就是语法错误，退出码 2。
3. **选后端**。默认解释器；开了 native 或 build 才走编译路径。
4. **执行**，`Interpreter(...).run(ast)`。这一步失败是运行错误，退出码 1。
5. **渲染错误**，把异常翻译成"第几行、为什么、怎么修、文档在哪"四段。

第 5 步是最容易被低估的一步。同样是"变量没定义"，一句 `NameError: text` 和一段带 `^^^^` 指位置、带"为什么会这样"、带"怎么修"的报错，学习成本差十倍。

### 20.5 错误是怎么变成那段报错的

你在书里见过很多次这种输出：

```
impor: 运行错误: 第1行: ModuleNotFound: 模块 std.text 未找到 [E1015]
  1 │ use std.text
    │ ^^^^^^^^
  为什么： 导入的名字在模块搜索路径里找不到对应的文件或包。
  修复： 确认文件名（含 .impor 后缀）与相对路径正确；可用 impor check-imports 核对 import 的路径。
  文档： docs/errors.md#E1015
```

它由三块拼起来：

- 位置块：行号、源码那一行、用 `^` 标出的列范围。列范围是词法阶段就记下来的，所以能精确到 `std.text` 这 8 个字符。
- 解释块："为什么"和"修复"来自错误码表，不是现场编的。30 个错误码，每个都有一套固定的说法。
- 文档锚点：`docs/errors.md#E1015`，点进去就是那一页。

这就是为什么第 7 章说"报错是产品"。错误码不是给人看的装饰，它是一条从终端直接通到文档的链路。

### 20.6 退出码全表

第 1 章当时写的是四个退出码。这里补全：5.17 里实际有六个。

| 退出码 | 含义 | 谁返回的 |
|---|---|---|
| 0 | 成功 | 正常结束 |
| 1 | 运行错误 | 脚本跑起来之后报错 |
| 2 | 语法错误或文件不存在 | 解析阶段就失败，或者给的路径压根没有这个文件 |
| 3 | 用法错误 | 命令写错、参数不认识 |
| 4 | 构建失败 | `build` / 原生后端编不出来 |
| 130 | 被中断 | 你按了 Ctrl+C |

多出来的两个不常用，但在自动化里很有用：CI 里看到 4，说明是工具链问题而不是代码问题；看到 130，说明是超时被杀，不是逻辑错。

**退出码 2 是一头两用。** 实测两种都给 2：`impor run 坏文件.impor`（语法不通过）打印 `impor: 语法错误: … [E2003]`；`impor run 没有这个文件.impor`（路径不存在）只打印一行 `impor: 文件不存在: …`。所以别以为 2 一定是你语法写错了——先看那一行有没有"文件不存在"四个字，写法问题要改代码，路径问题只要改命令。

### 20.7 自己动手：加第 40 个子命令

读完这一章，最该做的一件事是给 `_COMMANDS` 加一项。三步：

1. 找到 CLI 自己的 Impor 源码（`launcher/impor_cli.impor`），照着现有子命令写一个 `cmd_hello`，打印一句话，返回 0。
2. 在它的命令分发表里加一行 `"hello"`。
3. 重新自举，再跑 `impor hello`。

这一节原来是拿 `cli.py` 讲的：那时候 CLI 是 Python 写的，`_COMMANDS` 是一张 Python 字典，改完直接 `impor hello` 就见效。5.17 把 CPython 摘掉之后，CLI 自己变成了 Impor 程序——这件事本身就是全书最好的一个例子：**语言成熟到能写自己的命令行，它的工具链就不再是别人的附庸。**

代价是这一节没法再"改三行就见效"了：CLI 现在是自举产物，改完要走一遍自举链，第 16 章讲过那条链有多长。

这一个小实验，比读十遍"命令是怎么分发的"都有用。因为它让你看见：这个语言不是一块石头，它是一张可以往里加东西的表。

### 停下来，聊两句

**作者独白：** 我最开始写命令行的时候，所有子命令都塞在一个 `if/elif` 长链里，写到第二十个就再也看不懂了。后来改成字典，不是因为优雅，是因为我加第 21 个的时候改错了缩进，把整个文件搞崩了两次。

**问：** 现在为什么没有 `Impor.py` 那层启动器了？

**答：** 因为它曾经的价值就是"兜住 CPython"——读 VERSION、接住导入失败、把参数转给 Python 包。CPython 一走，这层壳就没活了，留着只会多一次进程启动、多一个版本对不上的机会。现在 `impor.cmd` 只做一件事：找到 `impor_native.exe`，把参数原样递过去。少一层壳，就少一种"报错到底出在哪一层"的困惑。

**问：** 39 个子命令是不是太多了？

**答：** 对一个教学语言来说确实多。但其中至少十个是给自己用的门禁（conformance、release-check、doctor），不算用户界面。判断标准很简单：文档里敢写的才叫功能，其余的是工具。

**问：** 加子命令会不会破坏兼容？

**答：** 不会。字典只增不改，老命令的行为不动。真正会破坏兼容的是改语法，所以语法冻结了。

### 彩蛋五｜改三行，为什么会红七条

给 `print` 加一个不换行的开关，只改了解释器里的几行。跑测试，红了七条，其中五条不是解释器的测试。

问题：另外那些测试在守什么？如果只让老解学会新玩法、不管别的后端，最先出事的是谁？

提示：第 16 章的"一条语句的一生"。答案见附录 G。

### 彩蛋六｜同一段代码，两种顺序

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 报数(序号)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第 "</span> + <span style="color:#0b7285">str</span>(序号) + <span style="color:#0a7d3f">" 句"</span>)
    <span style="color:#9b2393;font-weight:600">return</span> 序号

<span style="color:#0b7285">print</span>(报数(<span style="color:#b25000">1</span>), 报数(<span style="color:#b25000">2</span>))</code></pre>

在这台机器上跑，输出三行，先"第 1 句"，再"第 2 句"，最后才是"1 2"。换一个后端跑同一份源码，输出也可能是先"第 1 句"、再"1 2"、最后"第 2 句"。

问题：哪一种是"对的"？如果两种的退出码都是 0、都不报错，你凭什么说自己交付的是一个程序，而不是两个？

提示：想清楚"实参什么时候被算"和"print 什么时候动手"是两件事。答案见附录 G。


> **三分钟挑战 · 第 20 章**
> 程序退出码一共几个？分别代表什么？
> 答案和为什么在附录 G。


> **★ 彩蛋 · 第 20 章**
> 退出码 2 一头两用：语法错误，或者文件不存在。拿到 2 先找「文件不存在」四个字。

这章做完了？去网页版判「第 20 章」那五道题——同一批题，判完盖章。

## 21 规矩先立：一份 1241 行的规范

> **事故速报 · 第 21 章**
> 有人问："`class B : A` 这样写，B 是 A 的子类吧？"
> 作者说："文档里是。"
> 对方说："那你跑一下。"
> 跑完，B 不是。它悄悄把自己的父类丢了，一声没吭。

**前置**　第 20 章　｜　**约**　40 分钟　｜　**学完能**　看懂一份语言规范怎么定"谁错了"，以及为什么"已知偏差清单"比正文更重要

---

### 21.1 一个语言烂掉，从来不是因为写得少

5.17 这一轮，Impor 做的事情里最不显眼、也最要命的一件，是**先写规矩**。

不是写新功能。是把已经有的东西，一条一条钉死。

`docs/spec-5.17.2.md`，1241 行，第一行就写着：**规范版（Normative）——可据此判定"实现错了"还是"程序错了"**。

这句话值钱的地方在于后半句。在它之前，你和 Impor 吵架是吵不出结果的：你说文档这么写的，它说它就是这么做；你说它做错了，它说我这就是定义。两边都有理，因为**没有第三方**。

规范就是那个第三方。

### 21.2 它先把四种病列出来

这份文档开头不写"本语言特性如下"，它先写自己得了什么病。四条，一条比一条难看：

1. **同一写法文档合法、实现静默变义**——`class B : A` 丢掉父类，不报错；
2. **两个执行面结果不同，没人能说谁对**——`/` 是浮点、`div` 是整除、`%` 是第三套符号规则；
3. **文档之间互相矛盾**——`整数语义.md` 说超界字面量必被拒绝，实测只 WARN 然后回绕；
4. **测试红了几个版本没人管**——`test_semantic_honesty` 还在断言 `interface` 未实现。

这四条没有一条是"功能不够"。全是**记账不清**。

写语言的人最容易犯的错，就是以为bug是写错了一行代码。其实大部分 bug 是：你以为是 A，它做的是 B，而没有任何东西替你记着"A 到底是什么"。

### 21.3 三类条款，三种后果

规范把每句话分成三档，这一手很关键：

| 标签 | 含义 | 违反的后果 |
|---|---|---|
| **MUST / 必须** | 所有合规实现都要这样 | 实现缺陷，开 issue 改实现 |
| **MAY / 实现定义** | 程序合法，取值由实现决定 | 依赖具体取值即不可移植，**不算缺陷** |
| **DEVIATION / 已知偏差** | 规范这么要求，当前实现不这么干 | 记进清单，修完前按"实际行为"编程 |

第三档是整份文档最诚实的地方。

大多数语言文档只写前两档。写不出来第三档，是因为写第三档等于当众承认"我说的和我做的不是一回事"。

但只有写了第三档，你才知道**现在该按什么写代码**。修完之前照着规范写，程序就是错的——这不叫严谨，这叫自欺。

### 21.4 十二个偏差，一个一个钉

`§8 已知偏差` 列出了十二项。挑几个最有教学价值的：

**① 类继承静默失效（已修，5.17.2）**

`class B : A` 里的 `A` 不是父类。为什么？因为 Impor 里冒号 `:` 只是**块引导符**——`if x:`、`while x:`、`def f():` 后面都用它。写在 `class` 后面，它还是块引导符，`A` 就成了一句没人要的表达式。

结果是：你以为继承了，其实没有。**不报错**。

这就是最坏的一类 bug——不是它算错了，是它根本不打算算。

**② `type(null)` 三端三个答案（已修）**

同一个 `null`，解释器说一种类型，C 后端说另一种，WASM 说第三种。

三端不一致的时候，人会本能地问"哪个是对的"。规范的回答是：**先定一个，剩下两个改**。定的依据是"语义真源"——树遍历解释器的实际行为。

**③ `LLONG_MIN` 字面量写不出来（未修）**

`-9223372036854775808` 写不出来。因为词法先看到 `9223372036854775808`，这个数已经超出 int64 上限了，当场报溢出，根本轮不到前面那个负号。

这是个很典型的"边界比正文难"的例子。规范里没修，但写进了清单——**承认它存在，比假装它不存在有用**。

**④ EOF 的行号是 9999**

文件末尾补的哨兵行号是 9999。这个数字一旦漏到用户面前，人会以为自己写了个一万行的文件。

规范写得很硬：**任何面向用户的报错都不许显示它**。

### 21.5 错误码变成了契约

同一天落地的还有 `docs/errors.md`。

以前错误码是"顺手编的号"。现在它是**契约**：编号不复用、含义不改变。而且每一条报错必须包含五项：

1. 位置：`第 3 行 列 5`
2. 人话原因：`为什么：...`
3. 怎么修：`修复：...`
4. 稳定错误码：`E1009`
5. 文档锚点：`docs/errors.md#E1009`

第五项是最狠的。报错最后一行会直接给你一个能点开的地址，点进去就是这个错的完整解释。

而且有工具盯着：`tools/error_audit.py` 用 20 条真实命令行探针逐项检查，任何一项缺失，审计直接失败。

这条规矩的意思是：**报错不是给你添麻烦，报错是产品的一部分**。报错写得烂，和功能写错是一个级别的事。

### 21.6 为什么这一章要放在最后讲

因为它是全书最难做到的一件事。

前面二十章教你怎么写代码、怎么让代码跑起来、怎么让它跑得快。这一章教你**怎么判断自己错没错**。

这两件事的难度不是一个量级。

写代码的时候，你是作者，你有解释权。写规范的时候，你是被告，你得把自己做过的事一条条摊开，让一个比你更严格的文本判你有没有达标。

大部分人做不到第二步，所以他们的项目永远停在"我觉得没问题"。

### 21.7 你现在能做的三件事

不用等到写语言才用得上：

1. **给你的项目写一份"已知偏差"清单**。不用长，五条就够。写清楚：文档说 A，实际是 B，什么时候修。
2. **给你的报错编号**。哪怕是个人项目。编号一稳定，你就不会随便改文案，一改就得想清楚为什么改。
3. **凡是你解释不清的地方，就是 bug**。不是"设计如此"，不是"用的人不懂"。解释不清，就是没想清楚。

> **本章一句话**
> 规范不是写给用户的，是写给你自己的。它的作用是：让你在三个月后，没法再骗自己。

---

## 22 快：把 25,600 行压进半秒

> **事故速报 · 第 22 章**
> 有人问："你这语言编译一个两万五千行的文件要多久？"
> 作者说："十五秒。"
> 对方说："……那不是比 Python 启动还慢？"
> 作者回去写了个新前端。第二天：0.39 秒。

**前置**　第 21 章　｜　**约**　45 分钟　｜　**学完能**　知道"测出来"和"感觉快"的区别，并且能看懂一次真实的性能攻坚

---

### 22.1 先把靶子立起来

目标定得很具体：**25,600 行 Impor 源码，编译进 1 秒**。

被测文件是 `big.impor`：25,602 行 / 444,614 字节 / 165,606 个 token，正确输出 `4849446`。

有具体文件、有具体输出、有具体秒数，这才叫目标。没有这三样，所谓的"优化"就是在原地转圈。

当时的情况：

| 方案 | 25,600 行耗时 | 说明 |
|---|---|---|
| 原始全后端 | **15.3 s** | ctrans + 类型闸门 + gcc |
| Python cfast 路线 | **2.2 s** | 上一轮的成果，卡在 Python 逐 token 的速度上 |
| fastc 纯 C 前端 | **0.39 s** | 本轮新增 |

从 15.3 到 0.39，三十九倍。

### 22.2 前四条路全都试过，全都差一口气

这一段才是本章的重点。因为它展示了一个真实工程师怎么被现实教育。

**第一条：Python 路线。**

Python 每秒能处理 32 万个 token。16.5 万个 token，光词法就要 0.52 秒；再加上生成 C 代码的 0.8 秒——**天花板就是 2.0 秒**。

再怎么优化，也不可能到 1 秒以内。这不是代码写得不好，是这条路的地基就在那儿。

**第二条：常驻进程。**

思路是：每次跑都要启动 Python、import 一堆模块，这个成本固定，那就不启动，挂一个常驻进程。

实测：`python -c pass` 要 0.465 秒，`import impor.cli` 要 0.621 秒。所以常驻能省 **0.45～0.6 秒**。

有用，但把 2.7 秒变成 2.21 秒，离 1 秒还差一倍多。

顺带发现一个坑：`impor serve` 状态文件在进程被强杀后会残留，端口指向一个死进程，新客户端直接卡住。要用得先 `impor serve stop`。

**第三条：多进程并行解析。**

8 核，理论上能快 4 倍吧？

实测：单进程 1.16 秒，8 个 worker 第一次 1.22 秒，第二次 1.08 秒，第三次 1.31 秒。

**没有加速。** 原因很清楚：93,402 个 AST 节点要从 8 个进程搬回主进程，序列化的时间把省下来的全吃掉了。进程越多，搬的东西越多。

这条路不是"实现得不好"，是**收益和成本在同一个量级**，注定做不成。

**第四条：修 imporc 的平方项。**

imporc 有个老毛病：每次拼接字符串都把整个缓冲复制一遍。文件一大，复杂度是 O(n²)。

修了之后能到 40 秒——但每行 1.55 毫秒的底子还在，仍然差 40 倍。

### 22.3 换掉的不是实现，是前提

四条路都撞墙，是因为它们共享同一个前提：**用解释器、用装箱的值，去处理每一个 token**。

只要一个 token 要变成一个 Python 对象，你就跑不过 Python 的对象开销。

于是 fastc 把前提换掉：

1. **不做 AST。** 词法出 token 数组，递归下降直接吐 C 代码。省掉建树和遍历两趟。
2. **不装箱。** 全部 `long long`，没有 `Val*` 堆对象。
3. **输出缓冲按 2 倍增长。** `realloc` 摊还 O(1)，彻底避开 imporc 那个"每次拼接复制整个缓冲"的平方项。
4. **不拼字符串做中间表示。** token 直接指向源串内部，零拷贝。

四条加在一起，复杂度全是线性的。25,600 行 = 0.16 秒。

拆开看：

| 环节 | 耗时 |
|---|---|
| fastc 前端（读入 + 词法 + 解析 + 生成 982KB C） | 0.156 s |
| tcc 编译 982KB C | 0.236 s |
| **纯编译合计** | **0.392 s** |
| 经 `fastc.cmd` 调用（含进程启动） | 0.49 / 0.49 / 0.52 / 0.52 / 0.60 s |

五次实测，最快 0.49，最慢 0.60，中位 **0.52 秒**。

### 22.4 快不是本事，"快而不错"才是

一个新前端最危险的地方，是它可能给你一个**看起来对、其实是错**的产物。

fastc 的处理方式很干脆：

- 只认一个明确子集。遇到子集外的语法，**立刻打印 `文件:行号` 并以退出码 3 结束**，绝不输出半成品。
- 上层拿到退出码 3 就回退到标准后端。所以不存在"编译出来了但结果不对"这种沉默失败。

然后有一道对拍：`tools/verify_fastc.py` 拿 50 个真实例子逐一跑。

结果：**正确 1 例、超出子集回退 49 例、输出不符 0 例、产物损坏 0 例**。

看到那个"1"你会觉得好笑——五十个例子里只有一个是它真吃了的。

但这才是正确的关系：**一个快速通道的价值，不在于能吃多少，而在于吃不下的时候老实说吃不下。**

### 22.5 同一天，解释器也被拆了四轮

编译快了，跑起来呢？

解释器这边做了四轮，最后一轮叫 L3：树遍历 + while 计划 + range 计划 + 一个 C 写的虚拟机。七条优化全部打开。

实测（同机、同进程交替 A/B，看比值不看绝对值，因为这台机器有 1.6–1.8 倍窗口噪声）：

| 条目 | 关掉加速 | 开加速 | 倍数 |
|---|---:|---:|---:|
| `for … in range()` 接快速计划 | 1006 ms | 2.8 ms | **357×** |
| 调用出现在表达式里（`s = s + f(i)`） | 1410 ms | 28 ms | **50×** |
| VM 加比较 + 条件跳转吃 `if` | 2594 ms | 5.0 ms | **517×** |
| `_fast_def` 放开多语句 + 局部变量 | 1657 ms | 37.5 ms | **44×** |
| 数组下标进 VM | 3519 ms | 10.5 ms | **334×** |
| 运行时编成原生 .so/.dll（20 万圈） | VM 2.9–4.4 ms | **0.63 ms** | 约 5–7× |

四层同进程 A/B：**L3 是 4.4 ms，L0 纯树遍历是 3305.9 ms，754.7 倍**。

而红线是：**功能一个字不改**。语法、报错文案、退出值、int64 溢出规则、`for`/`while` 退出后循环变量的取值，全部保持原样。只换执行方式。

这一条比数字重要。性能优化的边界，就是**不许改变你看得见的行为**。改了，那叫换了个语言。

四套差分共 88 例，全部 0 差异。

### 22.6 这一章真正想教的东西

不是"要用 C 写前端"。是三条方法论：

1. **先量，再改。** 15.3、2.2、0.39，三个数字摆出来，你才知道自己在哪一格。
2. **收益必须 A/B。** 常驻进程省 0.45 秒——这是 A/B 出来的，不是想出来的。多进程并行"理论上快 4 倍"——也是 A/B 出来的，结果是不快。
3. **撞墙四次之后，改前提。** 前四条路都在同一个前提里打转。真突破发生在你把前提换掉的那一刻。

第 3 条最难，因为它要求你承认：**不是我不够努力，是这条路本来就不通。**

> **本章一句话**
> 优化不是把代码写好看，是先把"到底多慢"变成一个数，然后一路砍到那个数为止。

---

## 23 从 ELF 到加载器：语言自己造一个世界

> **事故速报 · 第 23 章**
> 有人问："你的编译器能生成 Linux 的程序吗？"
> 作者说："能，已经生成出来了。"
> 对方说："那跑一个我看看。"
> 跑完，输出全对，退出码 139。
> 139 是段错误。

**前置**　第 22 章　｜　**约**　50 分钟　｜　**学完能**　明白"能生成"和"能跑对"之间隔着什么，以及为什么系统语言的门槛是硬件而不是语法

---

### 23.1 一天里最重要的一个数字：231

Impor 有一个后端叫 Native64。它不借 nasm、不借 gcc、不借 ld，自己把指令编成 x86-64 的字节，自己拼出一个 Windows 的 PE32+ 文件。

2026-12-05 那天，这个后端被要求做一件它没做过的事：**产出一个 Linux 的 ELF。**

三处断点，一处一处补：

| 症状 | 根因 | 修法 |
|---|---|---|
| `ELF 链接期未解析符号: VirtualAlloc` | GC 大对象块与字符串码点表**无条件**调 Windows 的 `VirtualAlloc` | 改走已有的 `_emit_mem_alloc` / `emit_anon_mmap`，按目标平台分派 |
| `ELF 链接期未解析符号: VirtualFree` | 回收大对象时无条件 `VirtualFree` | 新增 `linux_rt.emit_munmap`，Linux 下走 `munmap` |
| `exit(code)` 与程序结束用 `ExitProcess` | 内建 `exit` 与 `__start` 收尾只认 Windows | Linux 下改 `exit_group` |

三处修完，程序能跑、输出正确。

**然后每次退出都 SIGSEGV。**

查下去，问题在这一行：

```
SYS_EXIT_GROUP = 233
```

x86-64 的 `exit_group` 是 **231**。233 这个号不存在。

`syscall` 拿到一个不存在的号，返回 `-ENOSYS`，然后**继续往下执行**——落进数据区，崩。

于是你看到的现象是：**输出全对，退出码 139**。

这就是本章最值钱的一课。这个 bug 是纯语义错误：

- 静态检查发现不了——`233` 是个合法的整数；
- 字节级自检发现不了——ELF 结构完全正确，`readelf` 看一遍挑不出毛病；
- 只有**在一台真的 Linux 上跑一遍**，才能看见。

修正之后，五个用例退出码立刻全部正确。

| 用例 | 程序 | stdout | 退出码 |
|---|---|---|---|
| `s0_exit` | `exit(3)` | （空） | 3 |
| `s0_hello` | `print("hello")` | `hello` | 0 |
| `s0_str` | `"impor" + "!" + str(7)` | `impor!7` | 0 |
| `s0_list` | `[1,2,3,4]` + `for` 求和 | `10` | 0 |
| `s0_sum` | `while` 累加平方 | `5` | 0 |

产物结构：`Type: EXEC`（非 PIE），`ldd` 说 "not a dynamic executable"，`readelf -d` 说没有动态段。

一个不依赖任何 .so 的静态可执行文件，是 Impor 自己一个字节一个字节拼出来的。

### 23.2 把体积砍到 5 KB：不是代码小了，是填充没了

S0 过了之后，下一步是 `--freestanding`（裸机档）。

验收有两条：**体积压进 8 KB**，**能打印第一行字**。

结果：`exit(42)` 的程序 **5,024 字节**，能打印的程序 **5,200 字节**。

原来是多少？20,832 字节。

为什么能砍掉四分之三？**不是代码变小了，是填充没了。**

原来的布局很"正规"：`.text` / `.rodata` / `.data` 各按 0x1000（4KB）对齐，各占一个程序头（PT_LOAD）。内容只有 4,339 字节，却要补上 12KB 的页填充。

这么做是为了 W^X——代码不可写、数据不可执行。**普通程序就该这么做**，这是安全底线。

但裸机档不需要 W^X。它需要的是**一个能被引导器直接丢进内存的紧凑映像**。

于是新增了 `compact=True`：

| | 默认三段 | 紧凑单段 |
|---|---|---|
| 程序头数量 | 3 | 1 |
| 段权限 | R+X / R / R+W | R+W+X 一整块 |
| 段内对齐 | 0x1000 | 16（.text）/ 8（.rodata、.data） |
| `exit(42)` 产物 | 20,832 B | **5,024 B** |
| 打印程序产物 | — | **5,200 B** |

`readelf -lW` 看得很清楚：只有一个程序头，`LOAD ... RWE 0x1000`。

节区地址仍然满足**虚拟地址 = 文件偏移 + 0x400000**——所有 RIP 相对寻址的符号回填逻辑一行没动。变的只有"段怎么摆"。

顺手还加了个负向门禁：`s3_fs_nolist`——裸机档用列表必须失败。因为裸机环境里没有堆，用了就是错，**不许默默给你一个能跑但会踩内存的版本**。

门禁 16 / 16，在 Debian 6.6.95 x86-64 上真跑。

### 23.3 十四个内建，全落在真实系统调用上

裸机档光能打印不够。要有用，得能碰文件。

`std.os` 落了十四个内建，每一个都对应一个真实的 syscall：

| 内建 | syscall | 号 | 返回 |
|---|---|---|---|
| `os_open(path, flags, mode)` | open | 2 | fd（失败为负） |
| `os_read(fd, buf, len)` | read | 0 | 字节数（0 = EOF） |
| `os_write(fd, buf, len)` | write | 1 | 写入字节数 |
| `os_close(fd)` | close | 3 | 0 或负错误码 |
| `os_stat(path, buf)` | stat | 4 | 0 或负错误码（buf 要 144 字节） |
| `os_stat_size(buf)` | — | — | 读 buf+48 |
| `os_stat_mode(buf)` | — | — | 读 buf+24 |
| `os_lseek(fd, offset, whence)` | lseek | 8 | 新位置 |
| `os_mmap_file(fd, len, off)` | mmap | 9 | 地址（MAP_PRIVATE，写不回文件） |
| `os_mmap_shared(fd, len, off)` | mmap | 9 | 地址（MAP_SHARED，写会回文件） |
| `os_munmap(addr, len)` | munmap | 11 | 0 或负错误码 |
| `os_argc()` | — | — | 参数个数（含程序名） |
| `os_argv(i)` | — | — | 第 i 个参数的地址 |
| `os_strlen(p)` | — | — | 裸指针版 strlen |

全部要在 `raw { }` 里调用——参数里有裸地址，和 `peek/poke/alloc` 是同一类边界。

这个设计很值得学：**危险的东西不是不给你，是给你但让你必须签个字。**

`raw { }` 就是那个签名。你写下去的时候，自己知道自己在干什么。

门禁 21 / 21，真机跑。

### 23.4 一百二十行，写一个加载器

S5 是这个系列里最像"炫技"，也最有说服力的一步：

**Impor 现在能装载并运行另一个 Impor 程序。**

装载器本身是 **120 行 Impor 源码**写的。不用 libc，不用 ld.so，不用 `execve`。

它做的事：

1. 读子程序的 ELF 头；
2. 按每个段的 `p_vaddr` 铺到对应地址；
3. 按 `p_flags` 收回或放开权限；
4. 手工在栈上摆一个 ABI 规定的初始栈；
5. `jmp` 到 `e_entry`。

验收表里有几条特别硬：

| 项目 | 结果 |
|---|---|
| 装载器自身能跑（基址挪到 0x1000000） | ET_EXEC，entry `0x1006924`，3 个 PT_LOAD |
| 装载三段子程序并跳转 | 输出 `子程序已就位` / `1`，退出码 **7**（子程序自己的 7，不是加载器的） |
| 段权限与内核装载逐段一致 | `r-xp` / `r--p` / `rw-p` 三段区间完全相同 |
| 子程序的 `os_argc()` 认手工栈 | 打印 `1`，和内核装载同一份源码结果相同 |
| 错误路径 | 无参 rc=2、不存在 rc=3、非 ELF rc=4 |

"退出码 7 是子程序的，不是加载器的"——这句话是整张表里最漂亮的一行。它证明控制权真的交过去了。

做这件事之前，有两个缺口必须先补：

**缺口一：没有跨映像跳转。** 原来的指令编码器只有 `rel32` / `call_rip` / `jmp_rip`，全是"相对当前指令"的位移，只能在自己这个映像里挪。要跳到编译期根本不存在的地址，必须 `jmp r/m64`。于是加了两条：

```
jmp_reg(r)   FF /4 mod=11
call_reg(r)  FF /2 mod=11
```

**缺口二：加载器和子程序抢同一个地址。** 两者的 ET_EXEC 都从 `0x400000` 起。要是用 `MAP_FIXED` 把子程序铺到 `0x400000`，就把加载器"正在执行的那一页"覆盖了。

解法是给链接器加基址参数，`--base 0x1000000` 把加载器挪到 16MB 处，把 `0x400000` 完整让给子程序。

因为产物全是 RIP 相对寻址，改基址**不需要重定位表**——只改算 vaddr 的那三行。默认仍是 `0x400000`，既有产物一个字节都没变。

门禁 23 / 23。

### 23.5 最后一步：把"哪一段能写"交给硬件

再往下，就是内核了。

前一阶段做到的是"真实产物能在 ring3（用户态）跑干净"。这一阶段要把**"哪一段能读、能写、能执行"变成硬件管的事**。

问题出在页的粒度上。

引导前缀只给了 512 个 2MB 的大页（恒等映射）。在 2MB 粒度下，一个页里同时躺着：

- 产物的 `.text` / `.rodata` / `.data`（三个段全在 `0x400000–0x458000`）
- FXSAVE 区 `0x540000`
- ring3 栈顶槽 `0x5A0000`

而给用户"开权限"的最小单位是 **2MB**。

于是你为了把代码段开给用户，顺手把内核的 FXSAVE 区和栈槽一起交出去了。

这就是"段级权限"在 2MB 粒度下**根本表达不了**的意思。不是写得不好，是这个单位太大了。

解法：**换成 4KB 叶子页表**。引导期不换（那段是手写机器码，铺满 64MB 要 32 张页表、每条 PTE 都是一次 mov，机器码量翻好几倍），4KB 化交给内核自己按需做。

页表池：32 张 × 4KB = 128KB，正好铺满 0–64MB。64MB 以上继续用引导前缀留下的 2MB 大页——那里没有用户态的东西。

然后是 CR0.WP：打开之后，**内核自己也不能写只读页**。

这条最有意思。不开 WP，内核想改哪页改哪页，你设的只读权限对内核等于不存在。开了，内核写只读页也会触发异常——**权限对谁都算数**。

验证方式不是"看代码觉得对"，是在 ring3 里真撞两次墙，看两次 `err` 是不是各归各位。

### 23.6 这一章真正想教的东西

四条，一条比一条不像编程：

1. **"生成成功"是零分。** 0.39 秒编出来的东西，也可能一跑就 139。中间那道门，只能靠真机。
2. **不要用静态检查去验运行时的语义。** `exit_group = 233` 这种错，任何静态检查都是瞎的。
3. **粒度就是能力。** 2MB 页给不了段级权限，不是权限设计错了，是单位太粗。很多"做不到"，其实是"粒度不对"。
4. **权限要对谁都算数。** 只约束用户、不约束自己的规则，不叫规则，叫建议。

> **本章一句话**
> 系统语言和脚本语言最大的差别不在语法，在于：脚本语言错了就报个错，系统语言错了，机器会替你死一次。

---

## 24 自己把自己编出来：一条不经过 C 的链

> **事故速报 · 第 24 章**
>
> 那天我干了一件很土的事：把 `pe_gen.exe` 单独拷进一个空文件夹，旁边只放一个 `.impor` 文件，双击。
>
> 屏幕上跳出一行字：`生成 _pe_hello.exe ：代码 223 字节，文件 8704 字节`。
>
> 我双击那个 8,704 字节的产物，它打印 `hello Impor`，再打印 `42`，退出码 0。
>
> 这个窗口里没有 Python，没有 gcc，没有 tcc，没有任何一个 C 编译器。文件夹里只有两个文件：一个自己写的生成器，一个自己写的源码。
>
> 老周路过，看了一眼，说了一句让我记了很久的话：**「你这不是在编译，你是在生。」**

**前置**　第 23 章　｜　**约**　45 分钟　｜　**学完能**　看懂一条"源码 → exe"的完整链路，知道 PE 文件里每个字节为什么要放在那儿

### 24.1 先看这条链子

前面几章讲的编译，最后都要借别人的力气：`build` 借 tcc 或 gcc，`native` 只吃标量。这一章这条链子，谁都不借。

```
impor\imporc.exe        自举编译器（Impor 写的，由 Impor 编出来）
        │  build
        ▼
bootstrap\pe_gen.exe    原生后端（709,120 字节，同样由 Impor 编出来）
        │  读 .impor 源码
        ▼
foo.exe                 8,704 字节，只导入 kernel32.dll 的三个函数
```

三步，两个 exe 都是 Impor 自己编出来的，第三步产出的还是一个 exe。

命令只有两行：

```
bootstrap\native.bat foo.impor
bootstrap\pe_gen.exe foo.impor
```

第一个是包装，第二个是本体。重建 `pe_gen.exe` 自己，也用同一套：

```
impor\imporc.exe build bootstrap\pe_gen.impor -o bootstrap\pe_gen.exe
```

这条链子的意义不在"快"。上一章的 fastc 已经把 25,600 行压到 0.39 秒了，比快没有意义。

它的意义是：**一个语言的交付能力，最终要落在"我能不能不依赖任何别人的东西，交出一个能双击的东西"上。** 只要中间还有一环是别人的编译器，那一环就永远可以拒绝你、改变你、在你不认识的地方失败。

### 24.2 固定点：编自己，两次字节一样

自举这件事有一个硬判据，叫**固定点**（fixed point）。

拿 `imporc.exe` 去编译 `imporc.impor`，得到的新 `imporc.exe`，必须和原来那个**逐字节相同**。

```
impor\imporc.exe build bootstrap\imporc.impor -o impor\imporc.exe
```

跑一次，哈希不变；跑十次，哈希还是不变。这在数学上叫"映射的不动点"，在工程上叫"编译器已经能完整表达自己"。

为什么这个判据这么硬？因为它同时排除了三种假自举：

- **假的**：源码里偷偷调用 Python 解释器，产物当然一样，因为真正的活不是它干的。
- **半的**：只能编译子集，编自己时某些语法靠特判绕过去，一旦改一行就崩。
- **不稳的**：这一版能编，下一版不能，说明能力是靠巧合凑出来的。

只有真能自己吃自己、且吃出来的还是自己，才算闭环。

注意别把话说过头：`imporc` 目前是**过程式子集**编译器，类、异常、闭包这些它还不接，遇到会明确报错、退出码 3，不静默改语义。固定点证明的是"它对自己够用"，不是"它什么都能编"。

### 24.3 一个 8.5 KB 的 exe 里装了什么

先把实测摆出来。我写了一个两行的 `_pe_hello.impor`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"hello Impor"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#b25000">6</span> * <span style="color:#b25000">7</span>)</code></pre>

生成结果：**代码 223 字节，文件 8,704 字节**。跑起来输出 `hello Impor` 和 `42`，退出码 0。

223 字节的机器码，装进 8,704 字节的容器里，剩下的 8,481 字节全是"让 Windows 肯加载它"的结构。

容器是一个 PE32+ 文件，单节，节本体 8,192 字节：

| 区域 | 节内偏移 | 内容 |
|---|---|---|
| 代码区 | 0 – 6143 | 生成的 x64 机器码（223 字节，其余是预留） |
| 格式串 | 6144 – 6149 | `"%lld\n\0"` 保留，实际打印走手写十进制 |
| 字符串池 | 6150 – 7149 | 源码里的字符串字面量，上限 1,000 字节 |
| 导入描述符 | 7168 | 1 个 kernel32 描述符 |
| IAT / ILT | 7248 / 7280 | 3 项 |
| DLL 名 | 7312 | `kernel32.dll` |
| hint/name | 7328 / 7344 / 7360 | `GetStdHandle` / `WriteFile` / `ExitProcess` |

三个导入，就是它能做的全部"对外交流"：拿标准输出句柄、往里写字、退出。

这个节扩过两次：代码区 1,536 → 3,072 → 6,144，节本体 2,048 → 4,096 → 8,192。每次都是一个 `print` 就要一百多字节，很容易顶到预留区边界。

顶出去的表现很难看：**生成器写出一个 0 字节文件**，双击时 Windows 提示"`%1` 不是有效的 Win32 应用程序"。不是报错，是安静地什么都没写。这种坑只能靠"每次扩完立刻跑一个 hello"守住。

### 24.4 四个坑，一个比一个安静

这一节是本章最值钱的部分。四个坑的共同点是：**它们都不报错，只是给你一个错的结果。**

**坑一：描述符和 IAT 表项里要填 RVA，不是节内偏移。**

RVA = 节内偏移 + 0x1000。填成节内偏移，加载器会去文件头那片区域找 DLL 名，找不到就**静默放弃整个导入**——不报错，IAT 保持原值。程序照常启动，第一次 `call [IAT]` 直接跳到一个垃圾地址。

**坑二：`call [rip+d]` 里的 d 反而要用节内偏移。**

`reljump` 内部算的是"目标减下一条指令偏移"，两头都是节内偏移才自洽。有一次把目标改成 RVA，d 多出 0x1000，程序跳到 `0x2750` 白崩三轮。

所以这条规矩要背下来：**`reljump` 传节内偏移，描述符和表项传 RVA。** 同一个文件里两套坐标，各管一段。

**坑三：栈对齐必须用 `and rsp,-16`。**

加载器给入口点的 `rsp` 不保证是 16 的倍数。靠"push rbp 之后再减一个固定值"会算错，`call` 时错位 8 字节，kernel32 里的 SSE 指令随即崩——`0xC0000005`，偶尔变成 `0xC000001D`（非法指令），看起来像两个完全不同的 bug。

正确序言只有四行：

```asm
push rbp
mov  rbp, rsp
and  rsp, -16      ; 48 83 E4 F0
sub  rsp, N        ; N 取 16 的倍数
```

**坑四：`mov [rbp-8], rdi` 的 ModRM 是 `0x7D`，不是 `0xBD`。**

`89 /r` 这条指令里，`mod=01` 才是 disp8，`mod=10` 是 disp32。差一位，后面三条指令会被当成 32 位偏移量整个吞掉，`disp32` 变成天文数字，一进函数就 `0xC0000005`。

| 寄存器 | 正确 ModRM | 写错会变成 |
|---|---|---|
| rdi | `48 89 7D` | `48 89 BD` + 吞 3 字节 |
| rsi | `48 89 75` | `48 89 B5` |
| rdx | `48 89 55` | `48 89 95` |
| rcx | `48 89 4D` | `48 89 8D` |
| r8 | `4C 89 45` | `4C 89 85` |
| r9 | `4C 89 4D` | `4C 89 8D` |

还有一个更小的：**字符串池基址 = 格式串偏移 + 6**，不是对齐到 8 的 6160。错 2 字节，所有字符串都少掉开头两个字，`hello` 打成 `llo`。没人会怀疑是基址问题，只会怀疑自己的字符串拼接。

### 24.5 浮点：不用 printf，自己写 dtoa

整数打印好办，除十取余，倒着写。

浮点难。难在"0.1 + 0.2 应该打印什么"这个问题没有唯一答案：C 的 `printf("%g")` 给 0.3，Python 给 0.30000000000000004，Rust 给 0.30000000000000004 再裁。

`pe_gen` 的选择是：**自己写，固定 9 位小数**。

流程五步：抹掉符号位、取整数部分、余下的小数乘 1e9 取整、9 位倒着写进缓冲区并去掉尾部零、整数部分接在左边。整个过程一次 `WriteFile` 出去，不碰 msvcrt。

代价是它**不是"最短可往返表示"**：

| 表达式 | 输出 |
|---|---|
| `3.14` | `3.14` |
| `1.0 / 3.0` | `0.333333333` |
| `0.1 + 0.2` | `0.3` |
| `-1.25` | `-1.25` |
| `1 + 0.5` | `1.5` |

`0.1 + 0.2` 打出来是 `0.3`，不是因为它算对了，是因为第 10 位之后的误差被截断藏住了。这是**明确的设计取舍**，不是 bug——但它必须写在文档里，否则下一个人会拿它去做财务。

浮点常量怎么构造？不用十进制转二进制的算法，直接用硬件：

```asm
mov    rax, 314          ; 整数部分和小数部分拼成一个整数
cvtsi2sd xmm0, rax
mov    rcx, 100          ; 分母 10^k
cvtsi2sd xmm1, rcx
divsd  xmm0, xmm1
movq   rax, xmm0         ; 位模式回到通用寄存器
```

好处是硬件除法天生正确舍入，代价是每条浮点常量多 4 条指令（约 30 字节）。在一个 6,144 字节的代码区里，30 字节是要算的。

还有一条极易踩：**单目负号要翻符号位（`xor rax, 0x8000...`），不能用 `neg`。** `neg` 对位模式等于取补码，`-1.25` 会变成 `-3.5`。

### 24.6 这一章真正想教的东西

三条，一条比一条不像编程：

1. **"能生成"和"能运行"之间，隔着一整个文件格式。** 223 字节的代码能跑，靠的是 8,481 字节的容器摆对了位置。写语言的人有一半时间在摆容器。
2. **最贵的 bug 都不报错。** 这一章的四个坑，没有一个会告诉你"你错了"。它们给你一个 0 字节文件、一个垃圾地址、一个 `0xC0000005`。**验证只能靠"跑一遍看输出"，不能靠"看着像对的"。**
3. **不依赖别人，是要一处一处抠出来的。** 不依赖 Python 容易，不依赖 C 编译器难，不依赖 libc 打印浮点最难——最后这条是自己写了一个 dtoa。

> **本章一句话**
> 自举不是"我的语言能编我的语言"，是"我的语言编出来的东西，编出来的还是它自己，而且两次字节一样"。

---

## 终章 BOSS 战：六个数全错

到这儿，正文该讲的都讲完了。下面这份程序是我留给你的最后一关。

它只有三十行，能跑，不报错，退出码 0。但它打印的六个数，没有一个是对的。你要做的不是重写，是**找出来、改对**——六处，全在本书讲过的范围里。

计时开始。三十分钟为限，超过也不算输，只是别忘了自己花了多久。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// boss.impor</span>
<span style="color:#9b2393;font-weight:600">var</span> 分 = [<span style="color:#b25000">88</span>, <span style="color:#b25000">92</span>, <span style="color:#b25000">79</span>, <span style="color:#b25000">100</span>, <span style="color:#b25000">64</span>, <span style="color:#b25000">80</span>]

<span style="color:#9b2393;font-weight:600">def</span> 总分(表)
    <span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#0b7285">len</span>(表))
        <span style="color:#9b2393;font-weight:600">set</span> s = s + 表[i]
    <span style="color:#9b2393;font-weight:600">return</span> s

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"① 最高分"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">arrpop</span>(分))

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"② 最低分"</span>)
<span style="color:#0b7285">arrsort</span>(分)
<span style="color:#0b7285">print</span>(分[<span style="color:#b25000">0</span>])

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"③ 平均分（要整数）"</span>)
<span style="color:#0b7285">print</span>(总分(分) / <span style="color:#0b7285">len</span>(分))

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"④ 从 3 数到 1，共几次"</span>)
<span style="color:#9b2393;font-weight:600">var</span> k = <span style="color:#b25000">3</span>
<span style="color:#9b2393;font-weight:600">var</span> 次 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">while</span> k &gt;= <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">set</span> 次 = 次 + <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">set</span> k = k - <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(次)

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"⑤ 前三名一共几个人"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 人 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">3</span>)
    <span style="color:#9b2393;font-weight:600">set</span> 人 = 人 + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(人)

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"⑥ 80 分及以上几个人"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 及格 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#0b7285">len</span>(分))
    <span style="color:#9b2393;font-weight:600">if</span> 分[i] &gt; <span style="color:#b25000">80</span>
        <span style="color:#9b2393;font-weight:600">set</span> 及格 = 及格 + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(及格)</code></pre>

它现在打印的是这六个数：

```text
① 最高分
80
② 最低分
88
③ 平均分（要整数）
84.6
④ 从 3 数到 1，共几次
4
⑤ 前三名一共几个人
2
⑥ 80 分及以上几个人
3
```

正确答案是 `100`、`64`、`83`、`3`、`3`、`4`。六个全不一样——不是巧合，是六个 bug 各管一处。

给三条提示，按需拆封：

1. 第一处改不对，后面的数会跟着错。**先修 ①，再看 ③**，你会亲眼看见一个 bug 怎么污染整张表。
2. 有三处是"你以为它原地改了，其实没改"，或者"你以为它没改，其实改了"。第 6 章讲过这两个函数。
3. 剩下三处都在边界上：循环从几开始、到几结束、条件带不带等号。

答案、每处的错因、以及我自己第一次花了多久，都在附录 G 的最后一节。别急着看——**你只看答案的话，这三十行就白写了**。

这一关过了，你就可以合上书，去写自己的东西了。

## 番外 第一个用它的人

那年冬天，机房来了一个不写代码的人。

阿澄坐在最后一排，键盘敲得很轻，像怕吵到谁。她不问"怎么学编程"，她问的是："能不能让电脑每天说一句不一样的话？"

她爷爷住在城东那家医院，六楼，靠窗。她每天放学去看他，能说的话翻来覆去就那么几句：今天怎么样，疼不疼，我明天还来。她怕自己说重复的话，更怕有一天坐在床边，两个人都没话说，只剩输液器在响。

她想做一个程序：每天打开，屏幕上出现一句写给爷爷的话。今天是天气，明天是窗台那盆薄荷，后天是那把被她挪到太阳底下的椅子。

老周把这个活派给我，理由是"你写的东西能跑"。

我给了她五行：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> 句子 = [<span style="color:#0a7d3f">"今天天气很好"</span>, <span style="color:#0a7d3f">"窗台的薄荷长了两片新叶"</span>, <span style="color:#0a7d3f">"椅子我挪到有太阳的地方了"</span>]

<span style="color:#9b2393;font-weight:600">def</span> 说给(名字)
    <span style="color:#9b2393;font-weight:600">for</span> s <span style="color:#9b2393;font-weight:600">in</span> 句子
        <span style="color:#0b7285">print</span>(名字 + <span style="color:#0a7d3f">"，"</span> + s)

说给(<span style="color:#0a7d3f">"爷爷"</span>)</code></pre>

她按下回车，屏幕一行一行往下走：

```
爷爷，今天天气很好
爷爷，窗台的薄荷长了两片新叶
爷爷，椅子我挪到有太阳的地方了
```

她看了很久，说："原来它不会自己变。"

我说对，它只会照着你写的说。她就开始改。改到第十四句的时候停下来，问我："能不能让它自己挑一句？"

我告诉她：程序不会替你想词，但它会替你记事。你把这十四句存起来，它就一句都不会丢；你想加，往表里加就是了。

那天她走的时候，把打印出来的十四句话折好，塞进校服口袋。

后面的事我没全看见。只知道第二周她回了机房，句子变成二十一句，其中一句是"我今天考了八十七分，你先别急着夸我，先听我说完"。她笑着念给我听，念到一半停住，说："这句他听了会笑。"

再后来，她爷爷出院了。她把程序的名字从《每天一句》改成了《回家》。

学期末，她把那二十一句话打印出来贴在我桌上，最上面加了一行手写的字：**"谢谢你写的语言，它替我记着话。"**

老周转过来看了一眼，说："这就是一门语言活着的样子。"

我当时没接话。我心里想的是另一件事：这门语言是我在机房里一行一行敲出来的，五十五个关键字、一百四十五个内建、三十个错误码，每一样都是给"会写程序的人"准备的。可它第一次真正被用上，用户是一个不会写程序、只想让爷爷每天听点别的话的女孩。

她不在乎它有几个后端，也不知道什么是 `sealed`。她只知道那三行 `print` 后面，跟的是她想说的话。

后来我给 `yield` 写注释，写成"一个函数可以交回很多次值"。落笔的时候想起她那句"它不会自己变"。会变的从来不是程序，是写程序的人——她第二天又来了，带着十七句新的。

这就是这本书最想留给你的东西：语言不是给人看的展品，它是别人手里的一件工具。你把它做出来，它就不完全属于你了。某天有人拿它去做一件你从没想过的事——那个瞬间，它才算真的活了。

（这是番外，人物用了化名；代码是真跑过的，输出就是上面那三行。）

## 番外二 那个没被抽到的名字

苏老师是抱着机箱来的。两趟公交，机箱用一条旧围巾裹着，怕磕。

"这台还能开机，"她说，"就是装不上新软件。"

那台机器是三十二位的。三十二位的系统只认三十二位的 Python，而我发出去的便携版是六十四位的，双击以后什么也不发生，连报错都不给。她试了三个晚上，把网上的教程翻到第十页，最后认定是自己不会用电脑。

我跟她说不是。她的机器没坏，是没人再为它写东西了。

要做的事很小：每天上课前抽一个学生，上台念一句自己写的话。她说她试过硬点，点到谁谁不服，说不公平，所以想要一台不作弊的抽签筒。

我给了她八行：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.random

<span style="color:#9b2393;font-weight:600">var</span> 名单 = [<span style="color:#0a7d3f">"陈小雨"</span>, <span style="color:#0a7d3f">"李昊"</span>, <span style="color:#0a7d3f">"王思远"</span>, <span style="color:#0a7d3f">"赵一诺"</span>, <span style="color:#0a7d3f">"周乐"</span>, <span style="color:#0a7d3f">"林一鸣"</span>]

<span style="color:#9b2393;font-weight:600">def</span> 抽一个(表)
    <span style="color:#9b2393;font-weight:600">return</span> choice(表)

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"今天上台的是："</span> + 抽一个(名单))</code></pre>

她按下回车，屏幕上出来一行：

```
今天上台的是：陈小雨
```

她盯着看了三秒，说："它真的会自己挑。"

那天下午我教了她两条命令：一条让程序在这台机器上跑，一条把它编成 exe。内置的 tcc 本来就是三十二位的，编出来的 exe 拷到班上的电脑上双击就能开，不用装任何东西——这就是第 19 章那张表里的"方案二"。她记在一张纸上，字写得很大，一条一行。

第六周，名单加到三十个。第九周，她把开头那句"今天上台的是"改成了"今天想说话的是"。她说有的孩子背得滚瓜烂熟，站上去一句话都说不出来，"点名"和"想说话"是两件事，程序里改五个字就够了。

学期最后一节课，她把打印出来的名单给我看。四十二行，第三十七行后面空着一行。

"这是转走的那个，"她说，"开学第二周就走了，跟他爸去了外地。我没删。"

我问她为什么没删。

"万一他回来呢。"

我没接话。我心里算的是另一件事：那三个字在程序里是九个字节，在这一百四十二个学生会看见的名单里排第三十七位——它永远有可能被抽到，也永远不会被抽到。

她走的时候把那张纸折好塞进包里，跟阿澄当年塞进校服口袋的样子一模一样。我才发现，写代码的人和用代码的人，其实都在做同一件事：把怕丢的东西存起来。

那台机箱后来留在我这儿，我一直没装系统。开机时风扇会响三秒，像有人在里面翻了个身。

写程序的人容易把"数据"当成数字。可那四十二行名字不是数据，是四十二个人。你删掉其中一行，程序不会响一声，但有人会知道。

（这是番外，人物用了化名；代码是真跑过的，输出就是上面那一行。她当时用的是 5.17 版。）

## 番外三 第一封不是来骂人的信

信是夜里两点到的。

发信人姓陆，在县城一家网吧上夜班，负责给上机的孩子掐时间。他的程序很简单：一台机器开机，屏幕上就显示还剩多少分钟，到点前五分钟变红。他用我随包发的那个自举编译器把它编成 exe，挂在那台管机的电脑上，跑了两个月。

信里没有一句重话。他说：同一段代码，我这儿的打印顺序好像跟文档不一样，是不是我这台机器坏了？

他附了六行代码：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> 报数(序号)
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第 "</span> + <span style="color:#0b7285">str</span>(序号) + <span style="color:#0a7d3f">" 句"</span>)
    <span style="color:#9b2393;font-weight:600">return</span> 序号

<span style="color:#0b7285">print</span>(报数(<span style="color:#b25000">1</span>), 报数(<span style="color:#b25000">2</span>))</code></pre>

我这边跑出来是这样：

```
第 1 句
第 2 句
1 2
```

他说他那边是这样：

```
第 1 句
1 2
第 2 句
```

我坐在机房把这段代码跑了三遍，两遍一样，一遍又是一样——不是随机，是我这里本来就有两套东西在算：一套先把两个实参都算完再打印，一套算一个印一个。两个都返回 0，两个都不报错，两个都能交付。

那一刻我才明白他没坏，是我坏了。一门语言里，同一段代码有两种结果，而这两种结果都不报错——这比报错严重得多。报错会拦住你，静默不会。它让你以为自己懂了，然后在下一次交付的时候咬你一口。

那天夜里我把求值顺序定死：实参全部算完，再打印。改完之后我给它加了一个用例，文件名 `100_eval_order.impor`，扔进 conformance 里排第 100 个。

这个用例现在还红着一条——自举编译器那一路还没跟上，输出的顺序仍然是 1、1 2、2。我没把它标成"已知问题"跳过。红着就红着，它每天都在提醒我还有一件事没做完。

第二天我回了他一封信，很短：不是你的机器坏了，是我的两套东西不一致。谢谢你写下那三行输出。

他隔了一周才回。他说：我不是来挑错的，我只是想让它更好用。我这行没人学编程，我算不算第一个用户？

我回：算。而且你是第一个让我知道"两个都对"其实等于"两个都错"的人。

后来他把那个程序的名字改成了《还剩十二分钟》。他说孩子们总在最后一分钟才想起来存盘，名字起得准一点，能少挨两句骂。

结语里我写了三条，其中一条是"报错是产品，不是副作用"。这句话是他教我的：一个陌生人半夜写下的三行输出，比我自己跑一百遍更有用；因为他不在场，所以他看见了我看不见的东西。

门禁不是给自己看的，是替那些不在场的人守着的。

（这是番外，人物用了化名；两边的输出都是真实测得的结果，第二段的顺序差异出自自举编译器那一路。）

## 结语

这本书从"怎么装"讲到"怎么交给别人"，中间夹了一条语句的一生和一个命令的一生。

如果你只记住三件事，我希望是这三件：**先看版本，再看入口，最后才看代码；报错是产品，不是副作用；交付之前，先想清楚对方有什么。**

剩下的，都在仓库里。改坏了 `git` 会救你，改对了这门语言就往前走一小步。

最后一句实用的：这本书有三个形态，内容完全一致。`Impor从入门到精通.docx` 适合打印和批注，`Impor从入门到精通.html` 是单页版，左边是目录、按 `/` 直接搜章节、手机上也能看，`Impor从入门到精通.md` 是纯文本，方便你 fork 出去改。配的 `自测.impor` 有一百题，每章五题，学完一章就判一章，别攒到最后一起来。


## 第六部分　关键字全书：五十五个词，一章一个

前面六部分讲的是"怎么把程序写出来"。这一部分换个角度：把 5.17 的 55 个关键字一个一个掰开，每个词一章。

为什么要单独开一卷？因为前面的章节是"按活儿讲"——讲循环的时候顺手带过 `break`，讲类的时候顺手带过 `override`。顺手带过的词，你下次单独遇到它就会犹豫：这个能不能用？写错了报什么？和那个长得像的有什么区别？这一卷就是回答这些犹豫的。

## 0.1 这一卷的规矩

**每章版式固定**，六块：

| 块 | 回答什么 |
|---|---|
| 一句话 | 这词到底干什么 |
| 形状 | 语法长什么样，哪个符号不能少 |
| 例子 | 一份最小可跑的程序 |
| 实测 | 在 5.17 上真跑出来的输出 |
| 坑 | 最容易踩的两三处 |
| 撞谁 | 和哪个词最容易混 |

**所有例子都在 5.17 原生后端上真跑过。** 原生版起解释器已经归档，`impor` 只有一条链：`impor.exe` → `imporc.exe` → 随包 tcc → exe。所以这一卷写的"实测"，就是你自己敲 `impor run x.impor` 会看到的东西，不是理想中的语法。

## 0.2 先说一件要紧的事

`syntax_ref.py` 里那份字典，有一部分是**设计意图**，不是当前实现。比如 `for` 那条写着 `for i in 0..3`，`cls` 那条说它会清屏——但这两条在 5.17 原生后端都跑不通。

所以这一卷有个特殊标记：

- 章节标题后面带 **【可用】** 的，写什么跑什么。
- 带 **【半可用】** 的，语法认，但某条路走不通，章里会说清楚哪条路。
- 带 **【未实现】** 的，词在词法表里，编译器不认，章里给替代方案。

这不是挑刺，是省你的时间。一个初中生半夜写代码，最恨的就是"书上有、敲进去报错"。宁可提前告诉你哪个词现在别碰。

## 0.3 自己怎么查

任何一个词拿不准，两条命令：

```
# 语法条目 if（见 runtime/impor/syntax_ref.py）
impor doc if
```

第一条查语法条目，第二条查文档全文。两条都不用联网。

如果语法条目表和这一卷不一致，以这一卷为准——这一卷是跑出来的。

---

## 第 1 章　var：开一个变量 【可用】

**一句话**：给一个名字绑上一个值，这个名字之后就能当值用。

**形状**：

```text
var 名字 = 值
```

`var` 是"新建"，不是"赋值"。名字第一次出现必须带 `var`。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> name = <span style="color:#0a7d3f">"Impor"</span>
<span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">42</span>
<span style="color:#0b7285">print</span>(name)
<span style="color:#0b7285">print</span>(n)</code></pre>

**实测**：

```
Impor
42
```

**坑**：

1. **重复 `var` 同一个名字会报错。** 想改值用 `set`，不要再来一个 `var`。这是 Impor 和 Python 最大的手感差别之一——Python 里 `x = 1; x = 2` 天经地义，Impor 里第二句必须写 `set x = 2`。
2. **`var` 后面不能空着。** `var x` 不合法，必须当场给值。想先占个位就写 `var x = nil`。
3. **`var` 是语句，不是表达式。** 不能写 `print(var x = 1)`，也不能写 `var a = var b = 1` 这种链式。

**撞谁**：`set`。`var` 造新的，`set` 改旧的。写反了报的错完全不一样：多写 `var` 报"重复声明"，少写 `var` 报"变量不存在"。

---

## 第 2 章　set：改一个已有的变量 【可用】

**一句话**：把已经存在的名字指到新值上。

**形状**：

```text
set 名字 = 新值
set 对象.字段 = 新值
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">set</span> a = <span style="color:#b25000">2</span>
<span style="color:#0b7285">print</span>(a)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">var</span> total = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">set</span> total = total + <span style="color:#b25000">10</span>
<span style="color:#9b2393;font-weight:600">set</span> total = total + <span style="color:#b25000">5</span>
<span style="color:#0b7285">print</span>(total)</code></pre>

**实测**：

```
2
---
15
```

**坑**：

1. **`set` 不创建变量。** 名字从来没 `var` 过，直接 `set` 会报"变量不存在"。这条限制看着烦，其实是保护——打错一个字母，立刻就知道，而不是悄悄造了个新变量让你查半天。
2. **`set` 左边可以带点。** `set self.hp = 100` 是合法写法，改对象字段就靠它。这是 `set` 比 `var` 多出来的能力。
3. **`global` 和 `nonlocal` 必须写成 `global set`、`nonlocal set`。** 只写 `global x = 1` 不行。这一点第 50、51 章细讲。

**撞谁**：`var`。判断标准只有一条：这个名字之前 `var` 过没有。有过就是 `set`，没有就是 `var`。

---

## 第 3 章　const：钉死的值 【可用】

**一句话**：声明一个之后不许改的常量。

**形状**：

```text
const 名字 = 值
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">const</span> A = <span style="color:#b25000">10</span>
<span style="color:#9b2393;font-weight:600">const</span> PI = <span style="color:#b25000">3.14</span>
<span style="color:#0b7285">print</span>(A)
<span style="color:#0b7285">print</span>(PI)</code></pre>

**实测**：

```
10
3.14
```

**坑**：

1. **`const` 之后用 `set` 改会报错。** 这是它唯一的作用，也是最值钱的作用。写配置、写上限、写魔法数字，用它。
2. **整数和浮点都行，字符串也行。** 没有类型限制，`const NAME = "Impor"` 一样合法。
3. **`const` 是"不许再赋值"，不是"编译期常量"。** 别指望它在编译时被折叠进代码里——它挡的是人，不是优化器。

**撞谁**：`var`。区别只在"之后能不能 `set`"。拿不准就用 `var`，等真的被改坏了再换 `const`。

---

## 第 4 章　true：真 【可用】

**一句话**：布尔值里的"是"。

**形状**：

```text
true
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> ok = <span style="color:#9b2393;font-weight:600">true</span>
<span style="color:#9b2393;font-weight:600">if</span> ok:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"进来了"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">true</span>)</code></pre>

**实测**：

```
进来了
True
```

**坑**：

1. **打印出来是大写 `True`。** 你写 `true`，它打 `True`。做字符串比对的时候别拿 `"true"` 去比。
2. **`true` 不是 1。** 虽然很多语言里它们能互换，Impor 里别指望 `true + 1`。要做计数就老老实实用整数。

**撞谁**：`false`，还有 `"true"`（字符串）。带引号的是文本，不带引号的是布尔。

---

## 第 5 章　false：假 【可用】

**一句话**：布尔值里的"否"。

**形状**：

```text
false
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> ok = <span style="color:#9b2393;font-weight:600">false</span>
<span style="color:#9b2393;font-weight:600">if</span> ok:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"这行不会执行"</span>)
<span style="color:#9b2393;font-weight:600">else</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"走这里"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">false</span>)</code></pre>

**实测**：

```
走这里
False
```

**坑**：

1. **打印同样是大写 `False`。**
2. **`false` 不等于 `nil`。** `false` 是"明确知道是否定的"，`nil` 是"什么都没有"。判断"有没有值"用 `== nil`，判断"是不是真"直接 `if x:`。

**撞谁**：`nil` / `none` / `null`。这三个是空，`false` 是假。空和假在 `if` 里都会走 else 分支，但它们的语义完全不同，别混着用。

---

## 第 6 章　nil：什么都没有 【可用】

**一句话**：表示"没有值"。

**形状**：

```text
nil
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#9b2393;font-weight:600">nil</span>
<span style="color:#9b2393;font-weight:600">if</span> x == <span style="color:#9b2393;font-weight:600">nil</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"是空的"</span>)
<span style="color:#0b7285">print</span>(x)</code></pre>

**实测**：

```
是空的
None
```

**坑**：

1. **打出来是 `None`。** 写 `nil`，显示 `None`。这是历史遗留的显示方式，改不了，记住就行。
2. **`nil` 和 `0`、`""` 不是一回事。** `x == nil` 只在真的是空的时候成立，`x = 0` 之后它就不等于 `nil` 了。
3. **对 `nil` 做运算会炸。** `nil + 1` 直接报错，不会悄悄当 0。

**撞谁**：`none`、`null`。这三个是同一个东西的三种写法，见第 7、8 章。

---

## 第 7 章　none：什么都没有（别名）【可用】

**一句话**：和 `nil` 完全是同一个值，只是换了个词。

**形状**：

```text
none
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#9b2393;font-weight:600">nil</span>
<span style="color:#0b7285">print</span>(x == <span style="color:#9b2393;font-weight:600">none</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">none</span>)</code></pre>

**实测**：

```
True
None
```

**坑**：

1. **`nil`、`none`、`null` 三个词指向同一个值，`==` 互相成立。** 这是 Impor 少数几个"三写一"的地方，为了照顾从 Python、C、Go 过来的人。
2. **别在一个项目里三个混着用。** 能跑，但读的人会以为它们是不同的东西。挑一个，全书统一。

**撞谁**：`nil`、`null`。

---

## 第 8 章　null：什么都没有（别名）【可用】

**一句话**：还是那个空值，C 系写法。

**形状**：

```text
null
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#9b2393;font-weight:600">null</span>
<span style="color:#0b7285">print</span>(x == <span style="color:#9b2393;font-weight:600">nil</span>)
<span style="color:#0b7285">print</span>(x == <span style="color:#9b2393;font-weight:600">none</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">null</span>)</code></pre>

**实测**：

```
True
True
None
```

**坑**：

1. **三个词完全等价。** 上面三行 `True`、`True` 就是证据。
2. **`null` 不会变成 C 的 `NULL`。** 它不参与指针运算，就是那个唯一的空值。

**撞谁**：`nil`、`none`。三者随便挑一个，别乱换。

---

## 第 9 章　and：两边都真才真 【可用】

**一句话**：逻辑与。

**形状**：

```text
a and b
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">true</span> <span style="color:#9b2393;font-weight:600">and</span> <span style="color:#9b2393;font-weight:600">true</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">true</span> <span style="color:#9b2393;font-weight:600">and</span> <span style="color:#9b2393;font-weight:600">false</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">false</span> <span style="color:#9b2393;font-weight:600">and</span> <span style="color:#9b2393;font-weight:600">false</span>)</code></pre>

**实测**：

```
True
False
False
```

**坑**：

1. **会短路。** 左边已经假了，右边根本不执行。所以 `if x != nil and x.hp > 0:` 是安全的写法——左边挡不住的话，右边会炸。
2. **`and` 不是 `&&`。** 写 `&&` 是语法错误。

**撞谁**：`or`、`not`。见下面两章。

---

## 第 10 章　or：一边真就真 【可用】

**一句话**：逻辑或。

**形状**：

```text
a or b
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">true</span> <span style="color:#9b2393;font-weight:600">or</span> <span style="color:#9b2393;font-weight:600">false</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">false</span> <span style="color:#9b2393;font-weight:600">or</span> <span style="color:#9b2393;font-weight:600">false</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">false</span> <span style="color:#9b2393;font-weight:600">or</span> <span style="color:#9b2393;font-weight:600">true</span>)</code></pre>

**实测**：

```
True
False
True
```

**坑**：

1. **同样短路。** 左边真了，右边不执行。
2. **`or` 不做"取默认值"。** Python 里 `x or 5` 在 `x` 为空时给 5，Impor 里别这么写，老老实实 `if x == nil:`。

**撞谁**：`and`。

---

## 第 11 章　not：取反 【可用】

**一句话**：真变假，假变真。

**形状**：

```text
not 表达式
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">not</span> <span style="color:#9b2393;font-weight:600">true</span>)
<span style="color:#0b7285">print</span>(<span style="color:#9b2393;font-weight:600">not</span> <span style="color:#9b2393;font-weight:600">false</span>)
<span style="color:#9b2393;font-weight:600">var</span> ok = <span style="color:#9b2393;font-weight:600">false</span>
<span style="color:#9b2393;font-weight:600">if</span> <span style="color:#9b2393;font-weight:600">not</span> ok:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"反着来"</span>)</code></pre>

**实测**：

```
False
True
反着来
```

**坑**：

1. **`not` 的优先级比比较运算低。** `not a == b` 的意思是 `not (a == b)`，不是 `(not a) == b`。拿不准就加括号。
2. **`not` 和 `!=` 分工不同。** `not a == b` 和 `a != b` 结果一样，但后者更像人话，优先用 `!=`。

**撞谁**：`!=` 运算符。


## 第 12 章　if：条件成立就走进去 【可用】

**一句话**：条件为真时执行缩进块，为假整块跳过。

**形状**：

```text
if 条件:
    语句
```

冒号和缩进都不能少。缩进是语法，不是排版。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">if</span> a &gt; <span style="color:#b25000">0</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"正数"</span>)
<span style="color:#9b2393;font-weight:600">if</span> a &gt; <span style="color:#b25000">99</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"这行不会出现"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"不管怎样都打印"</span>)</code></pre>

**实测**：

```
正数
不管怎样都打印
```

**坑**：

1. **冒号漏了报错很难看懂。** 报的是"无法识别的语句 [ : ]"或者缩进相关的错，不会直接告诉你"缺冒号"。养成写完条件先敲冒号的手感。
2. **缩进不一致会炸。** 同一块里用一个 Tab，下一行用四个空格，编译器会认为你开了新块。
3. **`if` 的条件不要求是布尔。** 写 `if 1:` 能跑，但读的人会懵。条件写成能一眼看出真假的表达式。

**撞谁**：`while`。长得像，区别是 `if` 只走一次，`while` 走很多次。

---

## 第 13 章　else：条件不成立时走这里 【可用】

**一句话**：给 `if` 兜底。

**形状**：

```text
if 条件:
    语句
else:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">if</span> a &gt; <span style="color:#b25000">0</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"正"</span>)
<span style="color:#9b2393;font-weight:600">else</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"非正"</span>)</code></pre>

**实测**：

```
非正
```

**坑**：

1. **`else` 不能单独用。** 前面必须有一个 `if` 或 `elif`，否则报语法错。
2. **`else` 后面不能接条件。** 写 `else a > 0:` 是错的，条件只能挂在 `elif` 上。

**撞谁**：`elif`、`elseif`。

---

## 第 14 章　elif：多分支的第一个写法 【可用】

**一句话**：前面的条件都不成立时，再试这个。

**形状**：

```text
if 条件1:
    语句
elif 条件2:
    语句
else:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">if</span> n == <span style="color:#b25000">1</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"一"</span>)
<span style="color:#9b2393;font-weight:600">elif</span> n == <span style="color:#b25000">2</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"二"</span>)
<span style="color:#9b2393;font-weight:600">else</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"其他"</span>)</code></pre>

**实测**：

```
二
```

**坑**：

1. **从上往下试，命中一个就停。** 后面的 `elif` 不再判断。所以顺序有讲究：范围窄的放前面。
2. **`elif` 不是"再来一个 if"。** 独立的 `if` 会各自判断，`elif` 是一条链，只走一个分支。

**撞谁**：`elseif`。两个是同一个词的两种拼法，都认。

---

## 第 15 章　elseif：多分支的另一个拼法 【可用】

**一句话**：和 `elif` 一模一样，只是拼写不同。

**形状**：

```text
elseif 条件:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">if</span> n == <span style="color:#b25000">1</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"一"</span>)
<span style="color:#9b2393;font-weight:600">elseif</span> n == <span style="color:#b25000">2</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"elseif 也能到"</span>)
<span style="color:#9b2393;font-weight:600">else</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"其他"</span>)</code></pre>

**实测**：

```
elseif 也能到
```

**坑**：

1. **两种拼法可以在同一个文件里混用，都能跑。** 但别这么干，同一个链里挑一种写到底。
2. **`elseif` 是两个词粘在一起的，中间没有空格。** 写 `else if` 是另一种结构（`else` 里套 `if`），缩进层级会变。

**撞谁**：`elif`。选一个，全书统一。

---

## 第 16 章　switch：按值分岔 【半可用】

**一句话**：拿一个值去和一堆候选比，命中哪个走哪个。

**形状**：

```text
switch 值
    case 候选1:
        语句
    case 候选2:
        语句
    default:
        语句
```

**注意：`switch` 后面不带冒号。** 这一点和 `if` 相反，是这一章最重要的一个细节。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">switch</span> n
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#b25000">1</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"一"</span>)
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#b25000">2</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"二"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"switch 结束"</span>)</code></pre>

**实测**：

```
二
switch 结束
```

**坑**：

1. **`switch n:` 带冒号跑不通。** 报"无法识别的语句 [ : ]"。记住：`if` 要冒号，`switch` 不要。
2. **不穿透，不需要 `break`。** 命中 `case 2` 就只执行那一段，不会像 C 那样掉进 `case 3`。这是 Impor 和 C 最大的行为差异，也是它比 C 省事的地方。
3. **`case 1, 2:` 这种多值写法不支持。** 报"无法识别的语句 [ , ]"。要匹配多个值就写多个 `case`，或者退回去用 `elif` 链。

**撞谁**：`if` + `elif` 链。分支少（两三个）用 `elif` 更像人话，分支多、都是等值判断才用 `switch`。

---

## 第 17 章　case：switch 里的一个候选 【半可用】

**一句话**：`switch` 的一个分支标签。

**形状**：

```text
case 值:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#0a7d3f">"b"</span>
<span style="color:#9b2393;font-weight:600">switch</span> s
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#0a7d3f">"a"</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"A"</span>)
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#0a7d3f">"b"</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"B"</span>)
    <span style="color:#9b2393;font-weight:600">default</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"其他"</span>)</code></pre>

**实测**：

```
B
```

**坑**：

1. **`case` 后面要冒号。** 注意和 `switch` 相反——`switch` 不带，`case` 带。
2. **字符串也能匹配。** 上面那个例子就是字符串 `switch`，跑得通。
3. **一个 `case` 只能写一个值。** 逗号分隔的写法不支持。

**撞谁**：`default`。

---

## 第 18 章　default：switch 的兜底 【半可用】

**一句话**：所有 `case` 都没命中时走这里。

**形状**：

```text
default:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">9</span>
<span style="color:#9b2393;font-weight:600">switch</span> n
    <span style="color:#9b2393;font-weight:600">case</span> <span style="color:#b25000">1</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"一"</span>)
    <span style="color:#9b2393;font-weight:600">default</span>:
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"其他"</span>)</code></pre>

**实测**：

```
其他
```

**坑**：

1. **`default` 放在最后。** 放中间也能编译，但读的人会以为后面还有分支。
2. **不写 `default` 就什么都不做。** 没有兜底也不报错，值不匹配就整块跳过。该兜底的地方记得写。

**撞谁**：`case`、`else`。

---

## 第 19 章　for：遍历一堆东西 【半可用】

**一句话**：把一个序列里的元素挨个取出来跑一遍。

**形状**：

```text
for 变量 in 序列:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> arr = [<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>]
<span style="color:#9b2393;font-weight:600">for</span> v <span style="color:#9b2393;font-weight:600">in</span> arr:
    <span style="color:#0b7285">print</span>(v)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#b25000">3</span>):
    <span style="color:#0b7285">print</span>(i)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#0a7d3f">"abc"</span>
<span style="color:#9b2393;font-weight:600">for</span> c <span style="color:#9b2393;font-weight:600">in</span> s:
    <span style="color:#0b7285">print</span>(c)</code></pre>

**实测**：

```
10
20
30
---
0
1
2
---
a
b
c
```

**坑**：

1. **`0..3` 这种范围写法在 5.17 原生后端跑不通。** 语法条目 `for` 那条写着 `for i in 0..3`，但真跑会报 `out2.c: invalid number`，C 编译失败。**要数数用 `range(0, 3)`**，这一条是本章最值钱的一句。
2. **`for v of arr` 不认。** 报"for/each 需要 in"。`of` 这个词在词法表里，但 `for` 只接 `in`。
3. **遍历时改数组长度，行为不确定。** 要边遍历边删，先复制一份再删。

**撞谁**：`while`。知道要跑几趟、或者有一堆东西要过一遍，用 `for`；只知道"跑到条件不成立为止"，用 `while`。

---

## 第 20 章　in：把变量和序列连起来 【可用】

**一句话**：`for` 里的连接词，本身不做事。

**形状**：

```text
for 变量 in 序列:
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">for</span> ch <span style="color:#9b2393;font-weight:600">in</span> [<span style="color:#0a7d3f">"x"</span>, <span style="color:#0a7d3f">"y"</span>]:
    <span style="color:#0b7285">print</span>(ch)</code></pre>

**实测**：

```
x
y
```

**坑**：

1. **`in` 只在 `for` 里有意义。** 别指望 `if x in arr:` 这种成员判断——5.17 没这个语法。
2. **`in` 不能换成 `of`。** 前面说过，`of` 会报"需要 in"。

**撞谁**：`of`（不认）、`import` 里的 `from ... import`（也是 `import` 这个词，但语义完全不同）。

---

## 第 21 章　while：条件真就一直转 【可用】

**一句话**：只要条件成立，就重复执行。

**形状**：

```text
while 条件:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">while</span> i &lt; <span style="color:#b25000">3</span>:
    <span style="color:#0b7285">print</span>(i)
    <span style="color:#9b2393;font-weight:600">set</span> i = i + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"结束"</span>)</code></pre>

**实测**：

```
0
1
2
结束
```

**坑**：

1. **忘了 `set i = i + 1` 就是死循环。** 而且 Impor 不会帮你检测，它真的一直转。写 `while` 的第一件事是把"什么时候退出"写出来。
2. **条件是每轮开头判断的。** 条件一开始就假，循环体一次都不执行——这一点和 `until` 正好相反（不过 `until` 现在跑不了，见第 24 章）。

**撞谁**：`for`。

---

## 第 22 章　break：立刻跳出整个循环 【可用】

**一句话**：不管还剩几轮，马上不转了。

**形状**：

```text
break
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> arr = [<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>, <span style="color:#b25000">40</span>]
<span style="color:#9b2393;font-weight:600">for</span> v <span style="color:#9b2393;font-weight:600">in</span> arr:
    <span style="color:#9b2393;font-weight:600">if</span> v == <span style="color:#b25000">40</span>:
        <span style="color:#9b2393;font-weight:600">break</span>
    <span style="color:#0b7285">print</span>(v)</code></pre>

**实测**：

```
10
20
30
```

**坑**：

1. **`break` 只跳出最里面那一层。** 两层循环里写 `break`，外层的还在转。
2. **`break` 后面不能再写语句。** 写了也永远执行不到，纯属误导读代码的人。

**撞谁**：`continue`。`break` 是"这局不玩了"，`continue` 是"这轮跳过，下轮继续"。

---

## 第 23 章　continue：跳过这轮剩下的 【可用】

**一句话**：当前这轮到此为止，直接进下一轮。

**形状**：

```text
continue
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> arr = [<span style="color:#b25000">10</span>, <span style="color:#b25000">20</span>, <span style="color:#b25000">30</span>]
<span style="color:#9b2393;font-weight:600">for</span> v <span style="color:#9b2393;font-weight:600">in</span> arr:
    <span style="color:#9b2393;font-weight:600">if</span> v == <span style="color:#b25000">20</span>:
        <span style="color:#9b2393;font-weight:600">continue</span>
    <span style="color:#0b7285">print</span>(v)</code></pre>

**实测**：

```
10
30
```

**坑**：

1. **`continue` 不是"跳过后面所有轮"。** 它只跳当前这一轮，`20` 跳过了，`30` 照常。
2. **`while` 里用 `continue` 要格外小心。** 如果 `set i = i + 1` 写在 `continue` 后面，那行永远不执行，循环立刻卡死。

**撞谁**：`break`。

---

## 第 24 章　until：先做一次再判断 【未实现】

**一句话**：设计上是 do-until 的收尾条件——先执行一次循环体，条件成立才停。

**形状**（字典里的写法）：

```text
do {
    语句
} until 条件
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
do {
    <span style="color:#0b7285">print</span>(i)
    <span style="color:#9b2393;font-weight:600">set</span> i = i + <span style="color:#b25000">1</span>
} <span style="color:#9b2393;font-weight:600">until</span> i &gt;= <span style="color:#b25000">3</span></code></pre>

```
第2行: NameError: 名字未定义：do [E1008]
```

**结论：`do` / `until` 这一对在 5.17 原生后端没有实现。** 花括号块也不被识别，报"无法识别的语句 [ { ]"。

**替代方案**：用 `while` 手动模拟"至少执行一次"。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">var</span> 第一次 = <span style="color:#9b2393;font-weight:600">true</span>
<span style="color:#9b2393;font-weight:600">while</span> 第一次 <span style="color:#9b2393;font-weight:600">or</span> i &lt; <span style="color:#b25000">3</span>:
    第一次 = <span style="color:#9b2393;font-weight:600">false</span>
    <span style="color:#0b7285">print</span>(i)
    <span style="color:#9b2393;font-weight:600">set</span> i = i + <span style="color:#b25000">1</span></code></pre>

**实测**：

```
0
1
2
```

**坑**：

1. **别被字典骗了。** 语法条目 `until` 那条明明白白写着用法和例子，跑起来是 C 编译错误。这一章就是提醒你：字典写的是意图，编译器才是事实。
2. **`do { }` 用的是花括号，Impor 其它块都用缩进。** 这种不一致本身就说明它是没走完的半成品。

**撞谁**：`while`。现在只能用 `while`。


## 第 25 章　def：定义一个函数 【可用】

**一句话**：把一段代码打包，起个名字，之后按名字调用。

**形状**：

```text
def 名字(参数1, 参数2):
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> add(a, b):
    <span style="color:#9b2393;font-weight:600">return</span> a + b
<span style="color:#9b2393;font-weight:600">def</span> greet(name):
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"你好，"</span> + name)
<span style="color:#0b7285">print</span>(add(<span style="color:#b25000">2</span>, <span style="color:#b25000">3</span>))
greet(<span style="color:#0a7d3f">"Impor"</span>)</code></pre>

**实测**：

```
5
你好，Impor
```

**坑**：

1. **`func` 和 `fn` 都不认。** 语法条目 `def` 里写着"func、fn 是 def 的别名"，但实测 `func mul(a, b)` 报"意外的缩进开始"，带冒号报"无法识别的语句 [ : ]"。**5.17 只有 `def` 这一种写法。**
2. **冒号要写。** `def add(a, b)` 后面必须有 `:`，否则报缩进错。
3. **参数不写类型也能跑。** 写 `a: int` 是给编译器和人看的门禁，不影响调用。

**撞谁**：`class`。函数是动作，类是模板。

---

## 第 26 章　return：把结果交出去 【可用】

**一句话**：结束函数，把值送回去。

**形状**：

```text
return 值
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> f(x):
    <span style="color:#9b2393;font-weight:600">return</span> x * <span style="color:#b25000">2</span>
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"这行永远不执行"</span>)
<span style="color:#0b7285">print</span>(f(<span style="color:#b25000">3</span>))
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">def</span> g()
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"没有 return"</span>)
<span style="color:#0b7285">print</span>(g())</code></pre>

**实测**：

```
6
---
没有 return
None
```

**坑**：

1. **`return` 后面的语句是死代码。** 写了不报错，但永远跑不到。
2. **不写 `return`，函数返回 `None`。** 上面 `g()` 就是证据。别指望它返回"最后一个表达式的值"。
3. **`return` 只能回一个值。** 要带多个值回来，打包成数组 `return [a, b]`。

**撞谁**：`exit`。`return` 只退出当前函数，`exit` 直接退整个程序。

---

## 第 27 章　exit：整个程序立刻收工 【半可用】

**一句话**：不管在哪一层，直接结束进程。

**形状**：

```text
exit(退出码)
```

**注意：必须带括号。** 裸写 `exit` 是另一回事。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"开始"</span>)
<span style="color:#9b2393;font-weight:600">exit</span>(<span style="color:#b25000">0</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"不会执行"</span>)</code></pre>

**实测**：

```
开始
```

**坑**：

1. **裸写 `exit` 跑不通。** 单独一句 `exit` 会报 `out2.c: 'g_exit' undeclared`，C 编译失败。**必须写成 `exit(0)`。**
2. **括号里的数字是退出码。** `exit(0)` 表示正常结束，非 0 表示出错。脚本被别的程序调用时，这个数字是唯一的信号。
3. **`exit` 不做清理。** 文件没关、缓冲没刷，它不管。要收尾就在 `exit` 之前做完。

**撞谁**：`return`。

---

## 第 28 章　assert：这里必须成立 【可用】

**一句话**：条件不成立就当场报错停下。

**形状**：

```text
assert 条件
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">assert</span> x == <span style="color:#b25000">2</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"通过了"</span>)
<span style="color:#9b2393;font-weight:600">assert</span> x == <span style="color:#b25000">3</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"这行不会执行"</span>)</code></pre>

**实测**：

```
通过了
ImporAssertionError: 断言失败
```

**坑**：

1. **失败时抛的是 `ImporAssertionError`，退出码 1。** 报错里只有"断言失败"四个字，不告诉你是哪个条件、在第几行——所以一个 `assert` 最好配一句 `print` 当路标。
2. **`assert` 是给"不该发生的事"用的。** 用户输入错了用 `if` 处理，程序自己的假设被打破了才用 `assert`。

**撞谁**：`raise`。`assert` 是"我不信这会是假"，`raise` 是"我要主动报一个错"。

---

## 第 29 章　cls：清屏 【未实现】

**一句话**：设计上是清空终端画面。

**形状**（字典里的写法）：

```text
cls
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"第一行"</span>)
<span style="color:#9b2393;font-weight:600">cls</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"清屏后"</span>)</code></pre>

```
第3行: NameError: 名字未定义：cls [E1008]
```

**结论：`cls` 在 5.17 原生后端没有实现。**

**替代方案**：现在没有干净的跨平台清屏。真需要就把输出刷成一片空行：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> i = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">while</span> i &lt; <span style="color:#b25000">30</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">""</span>)
    <span style="color:#9b2393;font-weight:600">set</span> i = i + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"清屏后"</span>)</code></pre>

**坑**：

1. **`cls` 不是"当前类"的意思。** Python 里 `cls` 是类方法的第一个参数，Impor 里它被占用来清屏了。从 Python 过来的人第一次看到必定误判。
2. **词在表里，编译器不认。** 语法条目 `cls` 给的例子能抄，跑起来是 C 编译错误。

**撞谁**：Python 的 `cls`（完全无关）。

---

## 第 30 章　class：定义一个类 【可用】

**一句话**：把数据和行为打包成一个模板。

**形状**：

```text
class 类名
    语句
class 子类(父类)
    语句
```

**注意：`class` 后面不带冒号。** 和 `switch` 一样，这是 Impor 的一个特殊之处。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> Dog
    <span style="color:#9b2393;font-weight:600">var</span> name = <span style="color:#0a7d3f">"旺财"</span>
    <span style="color:#9b2393;font-weight:600">def</span> bark()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"汪"</span>)
<span style="color:#9b2393;font-weight:600">var</span> d = <span style="color:#9b2393;font-weight:600">new</span> Dog()
<span style="color:#0b7285">print</span>(d.name)
d.bark()</code></pre>

**实测**：

```
旺财
汪
```

**坑**：

1. **`class Dog:` 带冒号跑不通。** 报"无法识别的语句 [ : ]"。`if`、`while`、`for`、`def` 要冒号，`class`、`switch` 不要——这是 Impor 最容易记混的一处，单独列在下面这张表里。

| 要冒号 | 不要冒号 |
|---|---|
| `if` `elif` `elseif` `else` | `class` |
| `while` `for` | `switch` |
| `def` `try` `catch` `finally` | `namespace`（虽然它跑不通） |
| `case` `default` | |

2. **类体里可以写 `var` 声明字段。** 上例的 `name` 就是字段，实例化后每个对象一份。
3. **继承写在小括号里。** `class Dog(Animal)` 表示 Dog 继承 Animal。

**撞谁**：`interface`、`namespace`。

---

## 第 31 章　new：造一个实例 【可用】

**一句话**：按类的模板在内存里造一个真实对象。

**形状**：

```text
new 类名(参数)
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> Point
    <span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">var</span> y = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">var</span> p = <span style="color:#9b2393;font-weight:600">new</span> Point()
<span style="color:#0b7285">print</span>(p.x)
<span style="color:#9b2393;font-weight:600">set</span> p.x = <span style="color:#b25000">5</span>
<span style="color:#0b7285">print</span>(p.x)</code></pre>

**实测**：

```
0
5
```

**坑**：

1. **抽象类不能 `new`。** 报"Base 是抽象类，不能 new；new 它的具体子类"。这是设计，不是 bug。
2. **`new` 造出来的是引用。** 赋给两个变量时它们指向同一个对象，改一个另一个也变。

**撞谁**：`class`。`class` 是定义，`new` 是使用。

---

## 第 32 章　abstract：抽象类，只能被继承 【可用】

**一句话**：标一个类"不许直接造对象，只能当爹"。

**形状**：

```text
abstract class 类名
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">abstract</span> <span style="color:#9b2393;font-weight:600">class</span> Shape
    <span style="color:#9b2393;font-weight:600">def</span> area()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">class</span> Square(Shape)
    <span style="color:#9b2393;font-weight:600">def</span> area()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">4</span>
<span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#9b2393;font-weight:600">new</span> Square()
<span style="color:#0b7285">print</span>(s.area())</code></pre>

**实测**：

```
4
```

**坑**：

1. **`abstract` 写在 `class` 前面。** 顺序反了不认。
2. **`new` 抽象类会当场报错。** 这是 `abstract` 唯一真正生效的地方——它把"不该实例化"从口头约定变成了编译错误。

**撞谁**：`interface`。抽象类可以有字段和实现，接口只有签名。

---

## 第 33 章　sealed：不许再继承 【未实现】

**一句话**：设计上表示"这个类是终点，谁也别想继承它"。

**形状**（字典里的写法）：

```text
sealed class 类名
    语句
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">sealed</span> <span style="color:#9b2393;font-weight:600">class</span> FinalBox
    <span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">var</span> f = <span style="color:#9b2393;font-weight:600">new</span> FinalBox()
<span style="color:#0b7285">print</span>(f.n)</code></pre>

```
第1行: NameError: 名字未定义：sealed [E1008]
```

**结论：`sealed` 在 5.17 原生后端没有实现。**

**替代方案**：写注释当约定，别指望编译器拦。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> FinalBox
    <span style="color:#9b2393;font-weight:600">var</span> n = <span style="color:#b25000">1</span>
<span style="color:#9b2393;font-weight:600">var</span> f = <span style="color:#9b2393;font-weight:600">new</span> FinalBox()
<span style="color:#0b7285">print</span>(f.n)</code></pre>

**实测**：

```
1
```

**坑**：

1. **旧教程里有一节专门演示"sealed 禁止继承"报错。** 那一节现在连编译都过不去，报的错和"禁止继承"完全无关。
2. **词在表里不等于能用。** 这一条在这一卷里出现很多次了，别再被词表骗。

**撞谁**：`abstract`（能用）、`final`（Impor 里没这个词）。

---

## 第 34 章　interface：只写签名不写实现 【可用】

**一句话**：定义一组合约，谁实现谁就得把这些方法写出来。

**形状**：

```text
interface 接口名
    def 方法()
```

**注意：成员只写签名，不写实现。** 写 `return 0` 会报"不能带实现；接口成员只写签名"。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">interface</span> Greet
    <span style="color:#9b2393;font-weight:600">def</span> hello()
<span style="color:#9b2393;font-weight:600">class</span> A <span style="color:#9b2393;font-weight:600">implements</span> Greet
    <span style="color:#9b2393;font-weight:600">def</span> hello()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"hi"</span>)
<span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#9b2393;font-weight:600">new</span> A()
a.hello()</code></pre>

**实测**：

```
hi
```

**坑**：

1. **接口成员绝对不能带缩进块。** `def hello()` 后面跟 `return 0` 立刻报错。这一点和字典里的例子相反——字典写错了。
2. **`interface` 后面不带冒号。** 和 `class` 一样。

**撞谁**：`abstract class`。接口没状态，抽象类有字段。

---

## 第 35 章　implements：声明实现某个接口 【可用】

**一句话**：告诉编译器"我这个类认这份合约"。

**形状**：

```text
class 类名 implements 接口名
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">interface</span> Runner
    <span style="color:#9b2393;font-weight:600">def</span> run()
<span style="color:#9b2393;font-weight:600">class</span> Cat <span style="color:#9b2393;font-weight:600">implements</span> Runner
    <span style="color:#9b2393;font-weight:600">def</span> run()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"猫在跑"</span>)
<span style="color:#9b2393;font-weight:600">var</span> c = <span style="color:#9b2393;font-weight:600">new</span> Cat()
c.run()</code></pre>

**实测**：

```
猫在跑
```

**坑**：

1. **`implements` 写在类名后面、父类后面。** 别放错位置。
2. **实现了接口但漏写方法，会在编译期报错。** 这是接口最实用的地方——不用等运行才发现少了一个方法。

**撞谁**：`override`（那是覆盖父类方法，两回事）。

---

## 第 36 章　override：覆盖父类方法 【未实现】

**一句话**：设计上标记"这个方法故意盖掉父类的同名方法"。

**形状**（字典里的写法）：

```text
override def 方法():
    语句
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> A
    <span style="color:#9b2393;font-weight:600">def</span> f()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"A"</span>)
<span style="color:#9b2393;font-weight:600">class</span> B(A)
    <span style="color:#9b2393;font-weight:600">override</span> <span style="color:#9b2393;font-weight:600">def</span> f()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"B"</span>)
<span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#9b2393;font-weight:600">new</span> B()
b.f()</code></pre>

```
第 5 行: class 体内未知语句 [ override ]
第 5 行: 编译失败，不生成产物
```

**结论：`override` 在类体里不被识别。**

**替代方案**：直接重写同名方法就行，5.17 天然支持覆盖，不需要任何标记。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> A
    <span style="color:#9b2393;font-weight:600">def</span> f()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"A"</span>)
<span style="color:#9b2393;font-weight:600">class</span> B(A)
    <span style="color:#9b2393;font-weight:600">def</span> f()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"B"</span>)
<span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#9b2393;font-weight:600">new</span> B()
b.f()
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#9b2393;font-weight:600">new</span> A()
a.f()</code></pre>

**实测**：

```
B
---
A
```

**坑**：

1. **不写 `override` 也能覆盖。** 子类里重名方法自动盖掉父类，这是 `override` 想标记却没标记成功的行为。
2. **代价是没有保护。** 你手滑把父类方法名打错一个字母，编译器不会提醒你"这不是覆盖，是新增"，只能自己看出来。

**撞谁**：`implements`。

---

## 第 37 章　super：拿到父类那份实现 【未实现】

**一句话**：在子类里调到父类被覆盖掉的那个方法。

**形状**（字典里的写法）：

```text
var 父 = super()
父.方法()
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> A
    <span style="color:#9b2393;font-weight:600">def</span> hi()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"A"</span>)
<span style="color:#9b2393;font-weight:600">class</span> B(A)
    <span style="color:#9b2393;font-weight:600">def</span> hi()
        <span style="color:#9b2393;font-weight:600">var</span> p = <span style="color:#9b2393;font-weight:600">super</span>()
        p.hi()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"B"</span>)
<span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#9b2393;font-weight:600">new</span> B()
b.hi()</code></pre>

```
第 11 行: C 编译失败，未生成产物
```

C 编译器真正报的是 `cannot cast 'struct Obj *' to 'struct <anonymous>'`——`super()` 返回的实例类型和父类方法的第一个参数对不上（前面那串路径每次编译都不一样，所以只留稳定那行）。

**结论：`super()` 在 5.17 原生后端的 C 生成里有类型转换错误，跑不通。**

**替代方案**：把要复用的逻辑抽成普通函数，父子都调它。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> common()
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"公共部分"</span>)
<span style="color:#9b2393;font-weight:600">class</span> A
    <span style="color:#9b2393;font-weight:600">def</span> hi()
        common()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"A"</span>)
<span style="color:#9b2393;font-weight:600">class</span> B(A)
    <span style="color:#9b2393;font-weight:600">def</span> hi()
        common()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"B"</span>)
<span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#9b2393;font-weight:600">new</span> B()
b.hi()</code></pre>

**实测**：

```
公共部分
B
```

**坑**：

1. **字典里还提醒"不能直接写 `super().hi()`"。** 现在连 `super()` 本身都不行，这条提醒已经没意义了。
2. **报错信息完全不指向 `super`。** 它说的是 `cannot cast 'struct Obj *'`，看着像编译器的内存问题，实际上是 `super()` 生成的代码不对。遇到这个错先查 `super`。

**撞谁**：`override`（同样没实现）、`implements`。

---

## 第 38 章　public：公开成员 【未实现】

**一句话**：设计上标记"这个成员外面能访问"。

**形状**（字典里的写法）：

```text
public def 方法()
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> C
    <span style="color:#9b2393;font-weight:600">private</span> <span style="color:#9b2393;font-weight:600">var</span> secret = <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">public</span> <span style="color:#9b2393;font-weight:600">def</span> get()
        <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#b25000">1</span></code></pre>

```
第 2 行: class 体内未知语句 [ private ]
第 2 行: 编译失败，不生成产物
```

**结论：`public` / `private` / `protected` 三个在类体里都不被识别。**

**替代方案**：5.17 里所有成员都是公开的，靠命名约定表达私有——前缀下划线。注意改字段必须带 `self.`。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> Counter
    <span style="color:#9b2393;font-weight:600">var</span> _hidden = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">def</span> add()
        <span style="color:#9b2393;font-weight:600">set</span> self._hidden = self._hidden + <span style="color:#b25000">1</span>
        <span style="color:#9b2393;font-weight:600">return</span> self._hidden
<span style="color:#9b2393;font-weight:600">var</span> c = <span style="color:#9b2393;font-weight:600">new</span> Counter()
<span style="color:#0b7285">print</span>(c.add())
<span style="color:#0b7285">print</span>(c.add())</code></pre>

**实测**：

```
1
2
```

**坑**：

1. **报错先撞 `private`。** 三个词里只要出现一个就报"class 体内未知语句"，`public` 单独写也一样。
2. **方法里改字段必须写 `self.字段`。** 只写 `set _hidden = ...` 会报"变量 _hidden 未声明"——编译器不认为你在指那个字段。这一条是这一章最容易栽的坑，比可见性本身更容易踩。
3. **下划线只是约定，编译器不管。** 外部照样能 `c._hidden` 读到，这是现在唯一的现实。

**撞谁**：`private`、`protected`。

---

## 第 39 章　private：私有成员 【未实现】

**一句话**：设计上表示"只有类自己能用"。

**形状**（字典里的写法）：

```text
private var 字段 = 值
```

**实测**：见第 38 章，同一个报错。

**替代方案**：同上，用 `_` 前缀当约定。

**坑**：

1. **旧教程有一节演示"私有字段越界访问报错"。** 那一节现在编译都过不去，报的是"未知语句"，不是"越界"。
2. **别指望它保护数据。** 现阶段想守住一个字段，只能不提供写它的方法。

**撞谁**：`public`、`protected`。

---

## 第 40 章　protected：家族内部可见 【未实现】

**一句话**：设计上表示"自己和子类能用，外面不行"。

**形状**（字典里的写法）：

```text
protected def 方法()
```

**实测**：与 `private` 同一条报错。

**替代方案**：没有任何运行期手段，只能靠命名和文档。

**坑**：

1. **三个可见性词是一条报错。** 看到"class 体内未知语句 [ xxx ]"，先想是不是写了 `public`/`private`/`protected`。
2. **删掉就能跑。** 这是最快的修法，别去查什么权限配置。

**撞谁**：`public`、`private`。

---

## 第 41 章　namespace：给一堆东西套个前缀 【未实现】

**一句话**：设计上把若干函数收到一个名字下面，调用时带前缀。

**形状**（字典里的写法）：

```text
namespace 名字
    def 函数(x)
        return x
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">namespace</span> Util
    <span style="color:#9b2393;font-weight:600">def</span> twice(x)
        <span style="color:#9b2393;font-weight:600">return</span> x * <span style="color:#b25000">2</span>
<span style="color:#0b7285">print</span>(Util.twice(<span style="color:#b25000">3</span>))</code></pre>

```
第1行: NameError: 名字未定义：namespace [E1008]
```

带冒号也不行：

```
第 1 行: 无法识别的语句 [ : ]
```

**结论：`namespace` 在 5.17 原生后端没有实现。**

**替代方案**：用文件名代替命名空间——把一组函数写进 `util.impor`（记得写 `export`），需要时 `import util` 再 `util.函数()`。这条路现在通了，第 42 章有完整实测；只想在同一个文件里分组，就用 `util_` 这样的名字前缀。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> util_twice(x)
    <span style="color:#9b2393;font-weight:600">return</span> x * <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">def</span> util_triple(x)
    <span style="color:#9b2393;font-weight:600">return</span> x * <span style="color:#b25000">3</span>
<span style="color:#0b7285">print</span>(util_twice(<span style="color:#b25000">3</span>))
<span style="color:#0b7285">print</span>(util_triple(<span style="color:#b25000">3</span>))</code></pre>

**实测**：

```
6
9
```

**坑**：

1. **两种写法都失败，说明不是拼写问题。** 带不带冒号都报错，是这个特性整体没接上。
2. **`util_twice` 这种命名不优雅，但它现在真的能跑。** 等 `import` 的跨文件调用修好，再换成真正的模块前缀。

**撞谁**：`import`（能用）、`class`（能用）。


## 第 42 章　import：把别的文件拿进来 【可用】

**一句话**：加载另一个 `.impor` 文件，用文件名当前缀调用其中的东西。

**形状**：

```text
import 模块名
模块名.函数()
```

模块名就是文件名去掉 `.impor`。

**例子**（`工具.impor` 与主程序放在同一目录）：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：工具.impor</span>
<span style="color:#9b2393;font-weight:600">def</span> 打招呼(名)
    <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"你好，"</span> + 名

<span style="color:#9b2393;font-weight:600">export</span> 打招呼</code></pre>

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// 文件名：主程序.impor</span>
<span style="color:#9b2393;font-weight:600">import</span> 工具
<span style="color:#0b7285">print</span>(工具.打招呼(<span style="color:#0a7d3f">"小明"</span>))</code></pre>

**实测**：

```
你好，小明
```

**中文模块名、中文函数名都能用**，这是 5.17 少见的宽松处。

**但标准库有一个雷区**：`import` 本身没坏，坏的是"标准库里那些纯 Impor 写的函数"。同一个模块里，转发的能用，纯实现的不行。

**对照表（全部实测）**：

| 调用 | 结果 |
|---|---|
| `mathx.gcd(12, 18)` | 6 |
| `mathx.sq(5)` | E1099 |
| `strx.upper("abc")` | ABC |
| `strx.repeat("ab", 2)` | E1099 |
| `fs.listdir(".")` | 目录列表 |
| `fs.read(...)` / `fs.exists(...)` | E1099 |

原因：`gcd` 在 C 运行库里有原生实现，`mathx.gcd` 只是转发过去；`sq`、`cube` 这些是纯 Impor 写的，编译时没被链进产物，运行时找不到。

**坑**：

1. **E1099 是运行期错误，编译是成功的。** 命令行先打印"已生成 xxx.exe"，然后才报错。看到"已生成"别以为万事大吉。
2. **同一个模块只准用一种导入方式。** 同文件里既 `import 工具` 又 `from 工具 import 打招呼`，会炸成 `g_imx____打招呼 undeclared`，见第 43 章。
3. **别混用"前缀"和"裸名"。** `import 工具` 之后必须写 `工具.打招呼(...)`；写成 `打招呼(...)` 找不到名字。

**撞谁**：`from`、`use`（三种导入只能选一种）、`export`（配套使用）。

---

## 第 43 章　export：把函数交给外面用 【可用】

**一句话**：声明这个模块里哪些名字允许被别的文件 import 到。

**形状**：

```text
export 名字
```

**例子**：

`mylib.impor`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> hi()
    <span style="color:#9b2393;font-weight:600">return</span> <span style="color:#0a7d3f">"hi"</span>
<span style="color:#9b2393;font-weight:600">export</span> hi</code></pre>

`main.impor`：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> mylib
<span style="color:#0b7285">print</span>(mylib.hi())</code></pre>

**实测**：

```
hi
```

**能跑。** 这一章此前被写成"导出的函数对面调不到，报 E1099"，实测推翻——那次的例子漏了 `export` 或模块没放在同目录，把"自己写错"记成了"语言坏了"。

**结论**：`export` 现在就是个正常的可见性声明：写了对面拿得到，不写对面拿不到。

**坑**：

1. **`export` 写在定义之后，单独一行。** 不是 `export def hi()`，是先把函数写完，再 `export hi`。
2. **不 export 的名字，外面真的拿不到**，而且报的错不指向 export——所以写完库第一件事是检查每个要用到的名字都 export 了。
3. **一个模块里可以 `export` 多个名字**，每个名字一行。
4. **同一个模块别同时用 `import` 和 `from` 导入。** 会炸成 `g_imx____打招呼 undeclared`（四个下划线），这是两套绑定各生一个符号撞在一起。

**撞谁**：`import`、`from`、`use`。一方导出，一方导入。

---

## 第 44 章　from：从模块里挑几个名字 【可用】

**一句话**：`from 模块 import 名字`，把某个名字直接拿到当前作用域，调用时不写前缀。

**形状**：

```text
from 模块 import 名字
from 模块 import 名字 as 别名
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">from</span> 工具 <span style="color:#9b2393;font-weight:600">import</span> 打招呼
<span style="color:#0b7285">print</span>(打招呼(<span style="color:#0a7d3f">"小明"</span>))</code></pre>

**实测**：

```
你好，小明
```

**带别名也通**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">from</span> 工具 <span style="color:#9b2393;font-weight:600">import</span> 打招呼 <span style="color:#9b2393;font-weight:600">as</span> hi
<span style="color:#0b7285">print</span>(hi(<span style="color:#0a7d3f">"小红"</span>))</code></pre>

```
你好，小红
```

**结论：`from` 能用。** 此前这一章被判成"未实现"，是因为当时测的是标准库里的纯 Impor 函数（`from mathx import cube`），那个函数本身在 C 后端就没有实现，和 `from` 无关。

**它真正会栽的地方是"混用"**：在同一个文件里既 `import 工具` 又 `from 工具 import 打招呼`，会炸：

```
out2.c:9380: error: 'g_imx____打招呼' undeclared
第 13 行: C 编译失败，未生成产物
```

**坑**：

1. **一个模块只选一种导入方式。** 要么全程 `import 工具` 加前缀，要么全程 `from`，不要两边都写。
2. **`from` 拿到的名字会跟本地变量抢地盘。** 本文件里再 `var 打招呼 = ...` 就覆盖了导入的名字。
3. **标准库的纯 Impor 函数仍然调不到**（`from std.mathx import sq` → `g_imx_std_mathx_sq undeclared`）。这是库的问题，不是 `from` 的问题。

**撞谁**：`import`、`use`、`as`。

---

## 第 45 章　use：把名字倒进当前作用域 【可用】

**一句话**：`use 模块` 把模块导出的名字直接倒进当前作用域，调用时不写前缀。

**形状**：

```text
use 模块
函数()
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.mathx
<span style="color:#0b7285">print</span>(gcd(<span style="color:#b25000">12</span>, <span style="color:#b25000">18</span>))
<span style="color:#0b7285">print</span>(is_prime(<span style="color:#b25000">7</span>))</code></pre>

**实测**：

```
6
True
```

**注意：`use` 之后不能再写模块名前缀。** 这是它和 `import` 唯一的、也是最容易混的区别：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">use</span> std.mathx
<span style="color:#0b7285">print</span>(mathx.gcd(<span style="color:#b25000">12</span>, <span style="color:#b25000">18</span>))</code></pre>

```
第109行: NameError: 名字未定义：mathx [E1008]
```

（第 109 行同样是内联后的行号——`use std.mathx` 会把模块正文整段铺进来。）

`use` 只倒名字，**不创建 `mathx` 这个模块对象**。要前缀就用 `import`，要裸名就用 `use`，别拧着来。

**结论：`use` 能用，但"只倒名字、不给模块对象"这个约束必须记住。** 此前这一章被判成"未实现"，是把它当 `import` 用了（写 `use` 又加前缀），错在写法，不在 `use`。

**坑**：

1. **`use` 不能配 `as`。** `use std.channel as ch` 报 `名字未定义：ch [E1008]`——`as` 没被当成别名语法，`ch` 就从来没被建立。
2. **"只写一行 use、不调用"能编译过。** 真的调到成员才炸，所以别拿"能跑起来"当验收。
3. **倒进来的名字会撞车。** 两个模块都有同名函数时，后 `use` 的盖掉先 `use` 的，不报警。

**撞谁**：`import`、`from`（三种只能选一种）。

---

## 第 46 章　as：起个别名 【半可用】

**一句话**：给导入的东西换个短名字。

**形状**：

```text
import std.mathx as m
print(m.gcd(12, 18))
```

**实测**：

```
6
```

**带 `std.` 前缀的模块，别名是能用的。** 但换成裸模块名就崩：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">import</span> mathx <span style="color:#9b2393;font-weight:600">as</span> m
<span style="color:#0b7285">print</span>(m.sq(<span style="color:#b25000">5</span>))</code></pre>

**实测**：

```
out2.c:9286: error: 'g_m' undeclared
第 2 行: C 编译失败，未生成产物
```

**结论：`as` 能不能用，取决于模块名指向谁。** 实测五种写法，只有两种不行：

| 写法 | 结果 |
|---|---|
| `from 工具 import 打招呼 as hi` | ✅ 你好，小红 |
| `import mylib as m`（本地文件模块） | ✅ 能用 |
| `import std.mathx as m` 后调 `m.gcd` | ✅ 6 |
| `import mathx as m`（标准库裸名） | ❌ `g_m` undeclared |
| `use std.x as y` | ❌ `g_y` undeclared |

**本地文件模块、带 `std.` 前缀的模块，都能起别名；标准库裸名、以及 `use ... as` 不能。**

**坑**：

1. **报错是 `'g_m' undeclared`。** 这里的 `g_m` 是编译器内部给变量生成的 C 名字，看着莫名其妙，其实是"你说的 `m` 这个模块根本不存在"。
2. **`as` 在别的地方也不认。** 类型转换 `x as int` 之类的写法，5.17 没有。
3. **同一个项目里两种写法混用会疯。** 要么统一 `import std.xxx as xxx`，要么统一 `import xxx` 加全名，别一半一半。

**撞谁**：`import`、`from`、`use`。


---

## 第 47 章　try：把可能出事的代码包起来 【半可用】

**一句话**：标出"这一段可能抛错"，交给后面的 `catch` 处理。

**形状**：

```text
try:
    语句
catch 错误类型:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#9b2393;font-weight:600">raise</span> Exception(<span style="color:#0a7d3f">"自定义错误"</span>)
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"抓到了"</span>, e)</code></pre>

**实测**：

```
抓到了 Exception: 自定义错误
```

**注意 `print` 用的是逗号，不是加号。** 写成 `print("抓到了：" + e)` 会报 E1002——Impor 不让字符串直接和异常对象相加。要么用逗号，要么 `print("抓到了：" + e.msg)`。

**坑**：

1. **`try` 后面要冒号。** 它属于"要冒号"那一类。
2. **`try` 必须配 `catch` 或 `finally`。** 光有 `try` 不合法。
3. **`try` 只能接住 `raise` 出来的错误。** 这是这一卷里最反直觉的一条——除零、断言失败这些"运行时自己炸的"，`catch Exception` 一律接不住，程序照样退出。详见下一章。

**撞谁**：`catch`、`finally`、`raise`。

---

## 第 48 章　catch：接住错误 【半可用】

**一句话**：错误抛出后在这里处理，程序不会崩。

**形状**：

```text
catch 错误类型 变量名:
    语句
```

**先说能接住的**：自己 `raise` 的东西，接得稳稳的。见第 47 章。

**再说接不住的**——这一条务必记牢：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#9b2393;font-weight:600">var</span> a = <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">var</span> b = <span style="color:#b25000">0</span>
    <span style="color:#0b7285">print</span>(a / b)
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"出错了"</span>, e)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"程序还在跑"</span>)</code></pre>

**实测**：

```
运行错误: 第0行: ZeroDivisionError: division by zero [E1001]
```

**`catch` 没被触发。** 程序直接以运行错误退出，`print("程序还在跑")` 一个字都没打出来。

**同样的还有断言失败**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#9b2393;font-weight:600">assert</span> <span style="color:#b25000">1</span> == <span style="color:#b25000">2</span>
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"接住了断言失败"</span>)</code></pre>

**实测**：

```
ImporAssertionError: 断言失败
```

**结论：现在能 `catch` 的，只有 `raise Exception(...)` 自己抛出来的错误。** 运行时内部产生的错误（E1001 除零、断言失败、E1099 找不到函数）不经过 `catch`，直接终止进程。

**坑**：

1. **别把 `catch` 当防弹衣。** 想防除零，就在除法前自己判断 `if b != 0:`，别指望 `catch` 兜住。
2. **变量名可以省。** 不关心错误内容就写 `catch Exception:`。
3. **`catch` 后面的类型现在基本只有 `Exception`。** 别的类型名写了也不一定能接。

**撞谁**：`exception`（抛出的类型名）、`raise`（能被接住的那个）。

---

## 第 49 章　finally：不管出没出错都执行 【可用】

**一句话**：收尾块，`try` 之后一定要跑的那段。

**形状**：

```text
try:
    语句
finally:
    语句
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"干活"</span>)
<span style="color:#9b2393;font-weight:600">finally</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"收尾"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"---"</span>)
<span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#9b2393;font-weight:600">raise</span> Exception(<span style="color:#0a7d3f">"炸了"</span>)
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"抓到"</span>, e)
<span style="color:#9b2393;font-weight:600">finally</span>:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"照样收尾"</span>)</code></pre>

**实测**：

```
干活
收尾
---
抓到 Exception: 炸了
照样收尾
```

**`finally` 是这一组里最健康的一个**——正常路径跑、异常路径也跑，两种都实测通过。

**坑**：

1. **`finally` 里别 `return`。** 它会盖掉 `try` 里的返回值，这种 bug 极难查。
2. **`finally` 接不住运行时错误。** 上面那个"除零"的例子，`catch` 没接住，`finally` 也一样不会执行——进程是直接退出的。
3. **收尾只能靠它。** `with` 没实现（第 54 章），手动 `try`/`finally` 是唯一的写法。

**撞谁**：`catch`。`catch` 处理错误，`finally` 保证必跑。

---

## 第 50 章　raise：主动抛一个错误 【半可用】

**一句话**：自己造一个错误往外扔。

**形状**：

```text
raise Exception("错误信息")
```

**注意：必须带类型名。** 裸写字符串不认。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> check(n):
    <span style="color:#9b2393;font-weight:600">if</span> n &lt; <span style="color:#b25000">0</span>:
        <span style="color:#9b2393;font-weight:600">raise</span> Exception(<span style="color:#0a7d3f">"不能是负数"</span>)
    <span style="color:#9b2393;font-weight:600">return</span> n
<span style="color:#9b2393;font-weight:600">try</span>:
    check(-<span style="color:#b25000">1</span>)
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"拦住了"</span>, e)
<span style="color:#0b7285">print</span>(check(<span style="color:#b25000">5</span>))</code></pre>

**实测**：

```
拦住了 Exception: 不能是负数
5
```

**坑**：

1. **`raise "不能是负数"` 不行。** 报的是"raise 后需要异常类型名"，编译期就拦下。必须写 `raise Exception("不能是负数")`。字典里给的裸字符串写法是错的。
2. **`raise` 之后那一行不会执行。** 它是"抛出即中断"，直接跳到 `catch`。
3. **没人 `catch` 就整个程序崩。** 报错信息就是括号里那句话，这是它最实用的场景——让错误信息说人话。

**撞谁**：`assert`、`exception`。

---

## 第 51 章　exception：错误类型名 【可用】

**一句话**：内置的"通用错误"类型，`raise` 和 `catch` 都用它。

**形状**：

```text
catch Exception e:
    ...
```

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">try</span>:
    <span style="color:#9b2393;font-weight:600">raise</span> Exception(<span style="color:#0a7d3f">"我造的错误"</span>)
<span style="color:#9b2393;font-weight:600">catch</span> Exception e:
    <span style="color:#0b7285">print</span>(e.msg)
    <span style="color:#0b7285">print</span>(e)</code></pre>

**实测**：

```
我造的错误
Exception: 我造的错误
```

**同一个错误对象，两种看法**：`e.msg` 只有消息本身，`e` 会带上类型前缀 `Exception: `。要拼字符串、要比对内容，用 `e.msg`。

**坑**：

1. **断言失败不能被它接住。** 第 48 章演示过，`assert 1 == 2` 抛的是 `ImporAssertionError`，`catch Exception` 拦不住。别指望 `Exception` 是万能的父类。
2. **`e.type` 不存在。** 报 E1006"Error 的实例没有属性 type"。只有 `.msg` 能用。
3. **`e` 不能直接拼字符串。** `"抓到" + e` 报 E1002，得用 `e.msg` 或逗号分隔。

**撞谁**：`raise`、`catch`。

---

## 第 52 章　global：声明"我用的是外面的那个" 【可用】

**一句话**：在函数里改模块级变量，必须先声明。

**形状**：

```text
global set 变量 = 值
```

**注意：是 `global set`，不是 `global`。** 这是 Impor 独有的双词写法。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">var</span> total = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">def</span> add(n)
    <span style="color:#9b2393;font-weight:600">global</span> <span style="color:#9b2393;font-weight:600">set</span> total = total + n
add(<span style="color:#b25000">3</span>)
add(<span style="color:#b25000">4</span>)
<span style="color:#0b7285">print</span>(total)</code></pre>

**实测**：

```
7
```

**坑**：

1. **必须写成 `global set`。** 单独一个 `global total` 后面再用 `set total = ...` 不一定生效，`global set` 是实测能跑的写法。
2. **能不用就不用。** 全局变量让函数变得不可预测——同一个输入，输出可能不一样。真要共享状态，用类的字段。
3. **`global` 只能在函数里用。** 在顶层写 `global set x = 1` 没有意义。

**撞谁**：`nonlocal`。`global` 管模块级，`nonlocal` 管外层函数。

---

## 第 53 章　nonlocal：声明"我用的是外面那层函数的" 【可用】

**一句话**：嵌套函数里改外层函数的变量，用它。

**形状**：

```text
nonlocal set 变量 = 值
```

同样要两个词连着写。

**例子**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> outer()
    <span style="color:#9b2393;font-weight:600">var</span> x = <span style="color:#b25000">10</span>
    <span style="color:#9b2393;font-weight:600">def</span> inner()
        <span style="color:#9b2393;font-weight:600">nonlocal</span> <span style="color:#9b2393;font-weight:600">set</span> x = x + <span style="color:#b25000">1</span>
        <span style="color:#9b2393;font-weight:600">return</span> x
    <span style="color:#9b2393;font-weight:600">return</span> inner()
<span style="color:#0b7285">print</span>(outer())</code></pre>

**实测**：

```
11
```

**坑**：

1. **`nonlocal` 找的是"外层函数"，不是"全局"。** 用错了报变量不存在。
2. **层数别太深。** 三层嵌套再加 `nonlocal`，读的人基本要画图才看得懂。超过两层就考虑改成传参数、返值。

**撞谁**：`global`。

---

## 第 54 章　with：自动收尾的块 【可用】

**一句话**：进块时调 `__enter__`，出块时调 `__exit__`——正常走完、中途 `return`、块里抛异常，三种情况都收尾。

**形状**：

```text
with 表达式 as 名字
    语句
```

带不带冒号都行（`with x as y` 和 `with x as y:` 都实测通过）。这是全书唯一"冒号可有可无"的块。

**例子**：自己写个"文件袋"，把收尾逻辑放进类里：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">class</span> 文件袋
    <span style="color:#9b2393;font-weight:600">var</span> 名 = <span style="color:#0a7d3f">""</span>

    <span style="color:#9b2393;font-weight:600">def</span> __init__(名字)
        <span style="color:#9b2393;font-weight:600">set</span> self.名 = 名字

    <span style="color:#9b2393;font-weight:600">def</span> __enter__()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"打开 "</span> + self.名)
        <span style="color:#9b2393;font-weight:600">return</span> self

    <span style="color:#9b2393;font-weight:600">def</span> __exit__()
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"关上 "</span> + self.名)

    <span style="color:#9b2393;font-weight:600">def</span> 写(内容)
        <span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"写入 "</span> + 内容)

<span style="color:#9b2393;font-weight:600">with</span> <span style="color:#9b2393;font-weight:600">new</span> 文件袋(<span style="color:#0a7d3f">"作业.txt"</span>) <span style="color:#9b2393;font-weight:600">as</span> f
    f.写(<span style="color:#0a7d3f">"第一行"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"结束"</span>)</code></pre>

**实测**：

```
打开 作业.txt
写入 第一行
关上 作业.txt
结束
```

**和真文件配合也能用**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">with</span> <span style="color:#0b7285">open</span>(<span style="color:#0a7d3f">"d.txt"</span>, <span style="color:#0a7d3f">"w"</span>) <span style="color:#9b2393;font-weight:600">as</span> f
    f.write(<span style="color:#0a7d3f">"abc\n"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">fileread</span>(<span style="color:#0a7d3f">"d.txt"</span>))</code></pre>

**实测**：

```
abc
```

内建的 `filewrite` / `fileread` / `fileexists` 也是通的，第 11.1 节讲过。

**结论：`with` 和文件读写，在 5.17 原生后端都能用。** 这一章此前被写成"未实现"，是照字典的"预留关键字"标注推的，实测推翻——**字典的档位标注不能当结论，一律 `impor run` 验**。

**坑**：

1. **别用 `fs.open`。** 那套旧 API 报 `AttributeError: File 的实例没有属性 _err` [E1006]，看着像 `with` 的问题，其实是 `fs.open` 自己坏。**内建 `open` 是好的，`fs.open` 是坏的**——同一个功能两个名字，只有一个是活的。这一条最容易把人误导成"with 没实现"。
2. **`__exit__` 收到的参数会被忽略。** 写 `def __exit__()` 或 `def __exit__(a, b, c)` 都能跑，但异常信息传不进去。想知道"是不是出错才退出来的"，只能自己在块里 `try`。
3. **`__enter__` 必须 `return self`**，否则 `as f` 拿到的是空值，块里一调就报属性不存在。
4. **别把 `with` 当 `try`。** 它只管"收尾"，不接异常——块里 `raise` 出去的错，照样往上冒。

**撞谁**：`try`、`finally`（互补关系，不是替代关系）；`open`（最常见搭档）。


---

## 第 55 章　yield：做成生成器 【未实现】

**一句话**：设计上让函数变成一个"能中途停下、下次接着跑"的生成器。

**形状**（字典里的写法）：

```text
def gen():
    yield 1
    yield 2
```

**实测**：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> gen():
    <span style="color:#9b2393;font-weight:600">yield</span> <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">yield</span> <span style="color:#b25000">2</span></code></pre>

```
第 2 行: imporc 暂不支持 yield 生成器（参考实现的 coroutine 尚未移植），本脚本请用 impor run / impor build / --py 跑
第 2 行: 编译失败，不生成产物
```

**这条报错文案本身有 bug**：它让你"用 impor run 跑"，可你正在用的就是 `impor run`；提到的 `--py` 开关在 5.17 也已经不存在了（`impor --help` 里整条链都不需要 Python）。所以它是从旧版本抄过来没改的提示，实际意思是"这个功能没移植"。

**替代方案**：要"一批一批给"，先造数组再遍历。

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#9b2393;font-weight:600">def</span> gen()
    <span style="color:#9b2393;font-weight:600">return</span> [<span style="color:#b25000">1</span>, <span style="color:#b25000">2</span>]
<span style="color:#9b2393;font-weight:600">for</span> v <span style="color:#9b2393;font-weight:600">in</span> gen():
    <span style="color:#0b7285">print</span>(v)</code></pre>

**实测**：

```
1
2
```

**坑**：

1. **`yield` 缺席的代价是内存。** 数组必须一次性全造出来，几百万条就爆了。现在没有懒加载的写法，数据量大要靠分页手动切。
2. **别指望 `--py` 能救。** 帮助里没有这个开关，加上去也一样报错。
3. **这条提示语值得提个 issue。** 如果哪天修好了，这一章就能从"未实现"变成"可用"。

**撞谁**：`return`。

---

## 卷末　五十五个词，一张表看完

这一卷讲完的 55 个词，按"现在能不能用"分四档：

**能直接用的（39 个）**

```
var set const true false nil none null
and or not
if else elif elseif switch case default
for in while break continue
def return assert
class new abstract interface implements
finally exception with
global nonlocal
import export from use
```

**换个写法就能用的（2 个）**

| 词 | 卡在哪 | 怎么办 |
|---|---|---|
| `exit` | 裸写不认 | 写成 `exit(0)` |
| `for` | `0..3` 范围语法坏 | 用 `range(0, 3)` |

**要看情况的（4 个）**

| 词 | 能用的一面 | 不能的一面 |
|---|---|---|
| `as` | `from 模块 import 名字 as 别名`、`import std.x as m` 能用 | 裸名 `import mathx as m` 报 `g_m`；`use` 不能配 `as` |
| `try` | 配 `catch`/`finally` 语法完全正常 | 只能接 `raise` 出来的错 |
| `catch` | 接得住自己 `raise Exception(...)` 的 | 接不住除零、断言失败，进程直接退 |
| `raise` | `raise Exception("…")` 好用 | 裸字符串不认，必须带类型名 |

**现在别碰的（10 个）**

| 词 | 现象 | 替代 |
|---|---|---|
| `cls` | C 编译失败 `g_cls` | 打印空行刷屏 |
| `until` | C 编译失败 `g_do` | `while` + 标志位 |
| `sealed` | C 编译失败 `g_sealed` | 注释约定 |
| `override` | class 体内未知语句 | 直接重写同名方法 |
| `super` | C 类型转换失败 | 抽公共函数 |
| `public` | class 体内未知语句 | 全靠公开 |
| `private` | class 体内未知语句 | `_` 前缀 + `self.` |
| `protected` | class 体内未知语句 | 靠文档 |
| `namespace` | 意外的缩进开始 | 函数名加前缀 |
| `yield` | imporc 未移植 | 返回数组 |

**怎么记这张表最省事**：39 个"能直接用"的已经覆盖了写程序需要的全部东西——变量、分支、循环、函数、类、异常收尾、资源回收、模块导入、作用域。不能用的 10 个，基本都是"让代码更整齐"的装饰性特性（可见性、继承约束、命名空间），缺了不影响你把程序写出来。

如果哪天你想用一个表里的词，先在命令行敲：

```
impor syntax 那个词
```

看看它给不给例子。给了例子也别急着抄，先 `impor run` 跑一遍——这一卷 55 章，唯一想让你记住的就是这一句。



## 附录

### 附录A 五十五个硬关键字

这一张表是词法层锁定的关键字，任何一个都不能当变量名。按用途分组记，比按字母背有用。

| 分组 | 关键字 |
|---|---|
| 声明与赋值 | var、const、set、def、class、new、super、cls |
| 分支 | if、elif、else、elseif、case、default、switch、until |
| 循环 | while、for、in、break、continue |
| 函数与返回 | return、exit、raise、assert、export |
| 模块 | import、from、as、use |
| 异常 | exception、try、catch、finally |
| 作用域 | nonlocal、global |
| 逻辑与字面量 | true、false、and、or、not、nil、null、none |
| 面向对象与命名空间 | abstract、implements、interface、namespace、override、private、protected、public、sealed、with、yield |

最后一组以前是「占位保留」，写了会报错。5.17 里**没有**"全部落地"——逐条实测的结果是：

| 词 | 实测 |
|---|---|
| `with` | 能用（配 `__enter__` / `__exit__`，见第 54 章） |
| `yield` | 写法被接受，但 imporc 报"未移植"（第 55 章） |
| `sealed` | C 编译失败 `g_sealed` |
| `super` | C 类型转换失败 |
| `override`、`public`、`private`、`protected` | class 体内报「未知语句」 |
| `namespace` | 报「意外的缩进开始」 |
| `abstract`、`interface`、`implements` | 声明层面可用，具体边界见第 33–38 章 |

真正「出现即拒绝」的仍然只有 `final`。计数还是五十五个——这些词从 5.2 起就锁在词法表里，能用不能用的差别不影响计数。

另外这几个是软关键字（在特定位置才有语法含义，平时可以当标识符，但不建议）：`match`、`struct`、`enum`、`repeat`、`this`、`static`、`readonly`、`fn`。`have` 和 `defer` 字典里有、**实测没语法**（`have` 报「期望 ) 实际 have」，`defer` 报「imporc 暂不支持 defer 清理块」），别用。还有 `async`、`await` 属于"已登记未实现"，用会报错。

### 附录B 内建函数速查

一百四十一个内建，按用途分组。查具体写法用 `impor doc 名字`（在官方文档里检索），或者直接翻 `syntax_ref.py` 里对应的条目——它给的是意思、格式、例子和例子说明四块。

这个数字不是记的，是数出来的：`docs/spec-5.17.md` 里写着同一个口径——55 个关键字 + 141 个内建 + 1 个运算符 `|>`，合计 197。`proc_spawn`、`proc_wait`、`proc_kill`、`mem_get8` 这四个在 5.17 里已经没有了。旧的 语法条目表 子命令在 5.17 没有原生实现，想看词法用 `impor tokens`、看语法树用 `impor ast`。

| 用途 | 函数 |
|---|---|
| 输出与输入 | print、input、inputstr、readln、open、exit、pause、sleep、breakpoint |
| 类型与转换 | int、str、list、type、type_of、to_num、to_str、len、hash、chr、ord |
| 数学 | abs、ceil、floor、round、div、sign、clamp、lerp、min、max、min_arr、max_arr、sum_arr |
| 字符串 | upper、lower、trim、strsplit、strjoin、strreplace、strfind、strstart、strend、strcut、strpad、strcount、strlines |
| 列表 | arrappend、arrinsert、arrremove、arrpop、arrsort、arrrev、arrdup、arrfill、arrfind、arrcount |
| 迭代与函数式 | range、map、filter、zip、enumerate、all、any |
| 文件 | fileread、filewrite、filewritebytes、filecat、filelines、fileexists、filesize、filelist、filemkdir、filemv、writeln |
| 数据格式 | json_encode、json_decode、regex_match、regex_find、regex_replace |
| 时间与运行信息 | clock、now、fps、frame、mem、memstats、gc、autogc、snapshot、watch、cpu_count、exedir、args、import_path、reload |
| 进程与系统 | system |
| 并发 | thread_spawn、thread_join、thread_alive、thread_id、run_tasks、task_status、wait |
| 锁与原子 | mutex_new、mutex_lock、mutex_unlock、mutex_trylock、cond_new、cond_wait、cond_wait_ms、cond_notify、cond_notify_all、atomic_new、atomic_add、atomic_sub、atomic_load、atomic_store、atomic_cas、atomic_exchange |
| 几何与颜色 | vec2、rgb、distance、angle、remap |
| 随机 | randi、randstr、seed、shuffle |
| 断言 | expect（assert 是关键字） |
| FFI | ffi_open、ffi_call、ffi_alloc、ffi_alloc_str、ffi_buffers、ffi_buffer_size、ffi_read_i64、ffi_read_f64、ffi_read_str、ffi_read_str_at、ffi_write_i64、ffi_write_f64、ffi_write_str |

### 附录C 标准库模块

| 分组 | 模块 |
|---|---|
| 文本与数据 | text、nstr、collections、ncollections、json、csv、table、regex、encoding、bytes、template、diff |
| 数学与统计 | mathx、stats、random、units、color、image |
| 算法 | sort、algo |
| 文件与系统 | fs、nfs、path、process、mem、store |
| 时间与并发 | time、thread、channel、sync、pool、atomic、ipc |
| 网络与服务 | socket、http、httpd、httpdbin、netbin、browser |
| 工程支撑 | log、config、cli、test、bench、metrics、cache、uuid、semver、validate、ui、vlist |

一共五十一个。这个数字是数出来的，不是记的：`impor/std` 下 52 个 `.impor` 文件，扣掉包入口 `__pkg__` 就是 51。5.17.0 版的书写的四十九个，漏了后加的 `store`（把 JSON 文件当薄表用，不引数据库驱动）和 `vlist`（长列表的窗口切片，纯函数，可单测）。以后再加模块，照这个法子数一遍就行，别信任何一版文档里的数字。

### 附录D 错误码速查

| 编号 | 含义 | 典型触发 |
|---|---|---|
| E1002 | 类型不匹配 | `"年龄" + 14`、`if 1` |
| E1005 | 值或转换不合法 | `arrremove(a, 0)` 找不到元素、`to_num("abc")` |
| E1008 | 变量未定义 | 忘写 `var`、拼错名字、少写 `self` |
| E1012 | 整数溢出 | 超过 64 位范围，需要 `--big` |
| E1015 | 模块未找到 | 路径错、`use` 与 `import` 混用、旧便携版缺 std（原生版起已随包内置） |
| E1099 | 参数个数不对 | 调用时实参与形参不匹配 |
| E2002 | 记号位置不合法 | `++`、`raise "文本"`、多参数 lambda 少括号 |
| E2007 | 语法已登记未实现 | 默认参数 `def f(a, b = 2)` |
| E2099 | 保留字或非法结构 | `until`、空类体、struct 里写方法 |

5.17 的契约层不走数字错误码，走名字。它们出现在 `run` 之前的类型检查阶段，一条程序可以同时报好几条：

| 名字 | 含义 | 典型触发 |
|---|---|---|
| interface-field | 接口里写了字段 | `interface 形状` 里写 `var 边数 = 3` |
| interface-body | 接口方法带了函数体 | 在 `interface` 里写实现 |
| implements-incomplete | 没实现接口的全部方法 | `implements 形状` 却少写 `周长` |
| implements-unknown | 接口名不存在 | `implements 形状s` 拼错 |
| class-not-abstract | `new` 了抽象类 | `new 动物()` |
| new-interface | `new` 了接口 | `new 形状()` |
| sealed-extended | 继承了 `sealed` 类 | `class 假币(币)` |
| override-missing | 标了 `override`，基类没这个方法 | 覆盖时写错方法名 |

完整的三十个数字错误码用 `impor explain 编号` 查，每个都有成因、修复和示例三段。

### 附录E 错误博物馆

这里收着二十七件展品。每一件都是真实踩过的坑，编号按发现顺序排，不按重要程度。

看展的方式跟看清单不一样：清单用来背，展签用来认。你遇到一个莫名其妙的报错，先在展厅里走一圈，看到"症状"对得上就停下来看"处方"，比从头查文档快得多。

四个展区，二十七件展品。进门吧。

看完一轮之后，末尾那张「诊断台」可以当复习用：遮住右边两列，只看症状，先猜它是哪一类错。

**第一展区　值与表达式**

**展品 01｜“这行在编辑器里能跑，命令行却报错”**

症状：同一行 `print(极限 + 1)`，编辑器输出 `9223372036854775808`，命令行报 `E1012 整数溢出`。

真相：int64 是交付口径，不是解释器的物理极限。`run`、`build`、`native`、`vm`、`wasm` 都按 64 位算；`repl` 和图形编辑器走的是裸解释器，任意精度。

处方：`--big` 和 `check-int` 在 5.17 都没有原生实现了——前者是幽灵开关（接受但什么都不做），后者查无此命令。能做的只有两件事：改数值范围，或者把大数拆成多步、每步自己验边界。别再照旧资料抄这两条命令了。

附注：`E1012` 的"修复"提示里写的是 `run 脚本.impor --big`，位置反了，照抄不管用。

**展品 02｜“七除以二，凭什么不是三点五”**

症状：`7 / 2` 得 `3.5`，但分页算出来的页数带小数。

真相：`/` 永远得浮点，整除要用 `div()`。

处方：`div(7, 2)` 得 `3`。要向上取整，自己补一步。

**展品 03｜“负数取余，符号怎么反了”**

症状：`-7 % 3` 得到 `-1`，不是预期的 `2`。

真相：`%` 的结果符号跟着被除数走。

处方：做环状下标时自己补正：`(i % n + n) % n`。

**展品 04｜“想写平方，结果语法错”**

症状：用两个星号写平方，直接解析失败。

真相：这门语言没有幂运算符。

处方：`x * x`，或者写个循环连乘。

**展品 05｜“加加写在词法表里，为什么用不了”**

症状：`i++` 报 `E2002 无法解析的记号 '++'`。

真相：`++`、`--` 只是词法层的记号，语句层不接受。

处方：`i += 1`。

**展品 06｜“一等于真？”**

症状：`1 == true` 为真，判断"是不是布尔"的判断全失效。

真相：布尔和整数比较时会当数值看，`true` 等于 `1`。

处方：判类型用 `type(x) == "bool"`。

**展品 07｜“花括号怎么被吃了”**

症状：字符串里的 `{名字}` 被当成插值，原样输出做不到。

真相：插值是默认行为。

处方：`\{` 和 `\}`。

**展品 08｜“字符串怎么没有大写方法”**

症状：`"abc".upper()` 解析失败，检查了十遍引号。

真相：字符串不是对象，没有成员方法。

处方：`upper("abc")`。所有字符串操作都是函数。

**第二展区　容器**

**展品 09｜“排序之后，它去哪儿了”**

症状：`arrsort(a)` 之后 `a` 丝毫未变，重启编辑器也没用。

真相：`arrsort` 返回新表，从不改原表。`arrrev`、`arrinsert`、`arrremove` 同理。

处方：`set a = arrsort(a)`。只有 `arrappend` 和 `arrpop` 会动原表。

**展品 10｜“我删的是下标，它删的是值”**

症状：`arrremove(a, 0)` 报"找不到元素 0"。

真相：参数是值，不是下标。

处方：先取值再删，或者用下标自己重建一张表。

**展品 11｜“弹出之后，表短了”**

症状：以为 `arrpop` 只是看一眼最后一个元素。

真相：它改原表，并返回被弹出的值。

处方：不想改就自己取 `a[len(a) - 1]`。

**展品 12｜“键不存在，程序直接炸”**

症状：`d["不存在的键"]` 报错退出。

真相：下标取不到就报错，这是刻意的。

处方：`get(d, 键, 默认值)`。

**展品 13｜“边遍历边删，删一半漏一半”**

症状：循环里删元素，结果漏掉了一批。

真相：删完下标整体前移，循环还按旧位置走。

处方：先记下要删的值，遍历完再统一处理。

**第三展区　函数与类**

**展品 14｜“照着报错提示写，又错了一次”**

症状：按 `E1099` 的建议写默认参数，换来 `E2007 默认参数尚未实现`。

真相：文档和实现不在一个版本上。

处方：可选参数用 `none` 当哨兵，函数里自己判断。

**展品 15｜“两个参数的 lambda 怎么写都不对”**

症状：`lambda a, b: a + b` 解析失败。

真相：多参数要加括号。

处方：`lambda (a, b): a + b`。

**展品 16｜“闭包里改了，外面没变”**

症状：闭包内改外层变量，外面读到的还是旧值。

真相：作用域是显式的，不说就是新建。

处方：改外层用 `nonlocal set`，改全局用 `global set`。

**展品 17｜“空类体和 struct 里的方法”**

症状：`class 空` 报错；在 `struct` 里写方法也报错。

真相：类体不能为空；`struct` 只装数据。

处方：类里至少放一个字段或方法；要行为就用 `class`。

**展品 18｜“字段明明在，就是找不到”**

症状：方法里直接写字段名，报未定义。

真相：访问字段必须显式。

处方：`self.字段`。

**第四展区　模块与运行**

**展品 19｜“use 完了，怎么没有模块对象”**

症状：`use 文件模块` 之后写 `fs.read(...)`，报未定义。

真相：`use` 只把名字倒进来，不造模块对象。

处方：要对象就用 `import 名 as 别名`。

**展品 20｜“装进 PATH 反而跑不了”**

症状：`impor run` 报 `E1015 模块未找到`，`impor doctor` 自检里标准库那几项也不绿。

真相：系统里的 `impor` 指向便携版，而便携版没把 `impor/std` 打进包。（5.17.0 已修：打包清单补上了这个目录。）

处方：升级到 5.17.0 以上；已经是 5.17 还报，就是 `runtime` 联接指错了目录，用 `mklink /J` 重连。

**展品 21｜“参数怎么是个函数”**

症状：`len(args)` 报 `object of type 'function' has no len()`。

真相：`args` 是函数，不是变量。

处方：`args()`。

**展品 22｜“异常被吞了，程序照跑”**

症状：输出全是 0，程序不报错。

真相：裸 `catch` 在缩进块下会静默吞掉异常，块体也不执行。

处方：永远写 `catch e`，并用 `e.msg` 打日志。

**展品 23｜“错误对象里怎么什么都没有”**

症状：`e.cause`、`e.stack` 取不到值。

真相：脚本层只暴露 `e.msg`。

处方：需要更多信息就自己往上抛一层，把上下文拼进消息里。

**展品 24｜“量词不生效，还不报错”**

症状：`\d{3}` 永远匹配失败，返回 False。

真相：`{n}` 量词没实现，而且静默失败。另外写文件时 `\n` 会变成 `\r\n`。

处方：用重复字符类 `\d\d\d`；做文本比对时留意换行符。

**展品 25｜“循环一次都没进去，还不报错”**

症状：`for c in "abc"` 里的语句一次都没执行，`len("abc")` 却老老实实是 3。程序跑完，退出码 0，打印一个看着合理的 0。

真相：字符串的迭代在两条路上给的答案不一样——默认路径拿到空，一次都不执行；强制走解释器（`IMPOR_RUN_NATIVE=0`）反而老老实实跑三次。两条路都不报错、不警告，退出码 0，所以"安静"是它们唯一的共同点。结论照最坏的情况写代码：当字符串不能 `for` 遍历。

处方：改用下标循环 `while i < len(s)`，取 `s[i]` 或切片 `s[i:i + 1]`。顺带记住 `strsplit(s, "")` 会报 `E1005 empty separator`，那条路不通。详见 2.4。

**展品 26｜“加个 self 就报缺参数”**

症状：`def add(self, a, b)`，调用写 `c.add(1, 2)`，解释器报"需要 3 个参数"。把它改成 `def add(a, b)` 反而正常。

真相：5.17.1 之前，解释器按"参数里写了 self"去绑方法，却用含 self 的形参表去对实参，于是三个形参对两个实参，错位一格——更糟的是 C 后端那一路不报错，直接把 1 绑给 self，安静地打出 `2`（正确答案是 3）。

处方：升级到 5.17.2。这一版在解析阶段统一把方法签名第 0 位的 self/this/cls 摘掉，四个后端都不再需要你手动对齐。旧版本上就始终写 `a, b`，别带 self。

**展品 27｜“中文类名，能跑不能编”**

症状：`class 计算器` 在解释器里一切正常，`impor build` 到 C 那一步却红出一片 `stray '\346' in program`。

真相：C 后端按原样把中文标识符拼成 C 符号（`mt_计算器`、`g_总和`），C 编译器只认 ASCII 标识符。

处方：5.17.2 起有两条路——快路径（cfast）遇到非 ASCII 标识符会主动退出、交给完整后端；C 后端把每个非 ASCII 字符转成 `_u<码点>_` 再去拼符号。类名、显示名仍然是中文，只有内部符号被换掉。旧版本上就先用英文类名。

展厅走完。这二十七件东西的共同点是：它们都不报"你错了"，而是安静地给你一个别的结果。真正花时间的从来不是报错，是这种安静。

#### 诊断台：先猜，再看答案

手里只有一句报错的时候，不用从第一件看起。下面这 19 行信号，先把中间那列"你猜"用铅笔填上——猜它是哪一类：**类型有口子**、**静默跳过**，还是**顺序与时机**。填完再往右看，对上了算你狠，对不上就正好知道该补哪一课。

猜错的那些行，回头去翻对应的展品。错得越多，这一趟越值。

| 你看到的信号 | 你猜（先填） | 展品 | 去哪一章 |
|---|---|---|---|
| `stray '\346' in program`、C 编译阶段报中文符号 |  | 展品 27 | 14.4 |
| 调用方法报"需要 N 个参数"，改签名才正常 |  | 展品 26 | 7.2 |
| 循环一次都没进去，`len` 却说是 3 |  | 展品 25 | 2.4、6.5 |
| 排序跑完，原表一个元素都没动 |  | 展品 09 | 6.1 |
| `\d{3}` 永远匹配失败，返回 False |  | 展品 24 | 11.4 |
| `E1015 模块未找到`，同一脚本换入口又正常 |  | 展品 19、20 | 1.2、9.1 |
| `++` 词法里有、语句层不认 |  | 展品 05、07 | 3.4 |
| `/` 算出 3.5，分页页数带小数 |  | 展品 02 | 3.1 |
| 负数取余，符号跟想反了 |  | 展品 03 | 3.1 |
| `1 == true` 竟然为真 |  | 展品 06 | 2.1 |
| 键不存在，程序直接炸 |  | 展品 12 | 6.3 |
| 边遍历边删，删一半漏一半 |  | 展品 13 | 6.5 |
| `raise "文本"` 报语法错 |  | 展品 14 | 8.1 |
| 空类体、struct 里写方法 |  | 展品 17 | 7.4 |
| 字段明明在，就是找不到 |  | 展品 18 | 7.3 |
| 异常被吞了，程序照跑 |  | 展品 22 | 8.2 |
| 错误对象里什么都没有 |  | 展品 23 | 8.3 |
| 装进 PATH 反而跑不了 |  | 展品 20 | 1.2 |
| 参数怎么是个函数（少写括号） |  | 展品 21 | 5.3 |

### 附录F 三十天路线

教程最容易死在"读完了但什么也没做出来"。所以这张表每天都有交付物，而且交付物必须是能跑的东西。

每天投入一小时左右，按"读一章、抄一遍、改一处、跑一遍"的节奏走。抄是第一步，改才是学会的那一步——不改，你只是在打字的复读机上过了三十天。

| 天数 | 内容 | 当天交付物 |
|---|---|---|
| 1 到 2 | 第 1 章：环境、四个入口、报错四段式 | 能跑通三个脚本，能解释退出码 |
| 3 到 5 | 第 2 章：值与变量 | 一个"个人信息卡"打印程序 |
| 6 到 7 | 第 3 章：运算符与管道 | 一个"单位换算"小工具 |
| 8 到 10 | 第 4 章：分支与循环 | 九九乘法表、素数筛 |
| 11 到 13 | 第 5 章：函数与闭包 | 十个函数的工具模块 |
| 14 到 16 | 第 6 章：容器 | 用字典做一个"通讯录" |
| 17 到 19 | 第 7 章：类与 struct | 一个"学生成绩"类体系 |
| 20 到 21 | 第 8 章：错误处理 | 给通讯录加上输入校验 |
| 22 到 23 | 第 9 章：模块与项目 | 把通讯录拆成三文件项目 |
| 24 到 25 | 第 10 到 11 章：标准库与数据 | CSV 转 JSON 的转换器 |
| 26 到 27 | 第 12 到 13 章：并发与工具链 | 测试文件 + 一次 lint/fmt 全绿 |
| 28 | 第 14 到 15 章：后端与 FFI | 把项目编成 exe |
| 29 | 第 16 章：源码与自举 | 用 `ir` 打印并解释一个函数 |
| 30 | 第 17 到 18 章：实战与清单 | 三个项目中的一个做成工具 |

走完这一圈，语法层面的东西基本不会再卡你。剩下的成长来自两件事：把项目做到别人能用，以及在遇到"文档说行、实际不行"时，自己去源码里找答案。

第三十一天开始，你就不再需要这本书的目录了。需要的时候，把附录 E 当词典翻。

### 附录G 彩蛋答案

**彩蛋一｜排序之后，它去哪儿了**

新表被创建出来了，但没人接住它——没有变量指向它，用完就被回收。`a` 从头到尾没被碰过。

所以"排序没生效"这句话本身是错的：排序生效了，只是结果落在了一个没人要的地方。判断一个函数会不会动手，别看动词，看它有没有把结果返回给你。

**彩蛋二｜少了一个人，为什么没人喊**

字典只记"有哪些键值对"，不记"本该有哪些键"。少一个键，对它来说是完全合法的状态，所以它不喊。

类把字段写在类体里，等于提前声明了一份契约。访问一个不存在的字段，不是"少了一项数据"，而是"写错了名字"，当场就该炸。

一句话：**字典不知道你想要什么，类知道。**

**彩蛋三｜四个线程，慢了一秒**

另外几个核没闲着，它们在等——等锁，等磁盘。真正并行起来的是"等待"，不是"计算"。

至于让四个线程各读各的、最后再加一次：可行，也确实能快，但前提是每个线程有自己的累加变量，最后只合并一次。如果四个线程仍然往同一个变量里写，那只是把排队的位置换了个地方。

**彩蛋四｜2.39 秒和 0.0164 秒**

绝大部分差距来自"解释器消失了"。树遍历解释器每走一个节点都要做一次分派、查一次变量表、验一次类型；编译成机器码之后，这些动作在运行期根本不存在。

C 编译器的优化是第二层收益，占比小得多。所以真正的加速不是"编译器更聪明"，是"少了一个每步都要问一遍的中间人"。

**彩蛋五｜改三行，为什么会红七条**

另外那些测试守的是同一件事：六个后端对同一份源码给出同一个结果。

只让解释器学会新玩法，最先出事的是 C 后端——它不认识这个语法，要么编译期拒绝，要么算出来的结果跟解释器不一样。native、vm、wasm 依次跟上。这就是能力矩阵和两道门禁存在的理由：它们不测你的功能，它们测你有没有撒谎。

**彩蛋六｜同一段代码，两种顺序**

两种都不是"对的"，因为它们不应该是两种。一个程序对同一份源码只该有一个答案；出现两个，说明"顺序"这件事从来没被规定过，只是各人各自的实现碰巧一样或者不一样。

关键在实参：`print(报数(1), 报数(2))` 里，两个 `报数` 是**先全部算完**、还是**算一个就印一个**，决定了那三行的先后。前者得到"第 1 句、第 2 句、1 2"，后者得到"第 1 句、1 2、第 2 句"。退出码都是 0，都不报错。

5.17.2 把这件事故意定死：实参全部算完，再打印。然后补了一条用例 `100_eval_order.impor` 钉住它——用例的意义不在"证明我修好了"，而在"下次谁改坏了，它先喊"。这条用例目前仍在自举那一路是红的，原因见 14.4 那张边界表。

一句话：**当两个结果都"不报错"时，你交付的不是一个程序，是两份可能的未来。**

#### 三分钟挑战答案

每章末尾那道题，答案都在这儿。**先自己动手，再翻页**——这些题里有六道的答案末尾带了一个字，集齐六个，能拼出一句话，说明你是真的一章一章走过来的。

第 0 章：你把 `version` 的数字抄下来了就对了。它未必等于目录名——目录名是人起的，版本号是程序说的。（暗号一：**跑**）

第 1 章：`run --big 脚本.impor` 生效。`--` 之后是脚本自己的参数，写在脚本名后面的 `--big` 会被当成脚本参数静默扔掉。

第 2 章：不吵了。5.14 会附带「算术 `*` 两侧类型不匹配」，原生版起这条警告没了，`"-" * 5` 干净输出。

第 3 章：`print(7 / 2)` 打印 `3.5`（类型是 `float`），`print(div(7, 2))` 打印 `3`。至于 `7 // 2`——`//` 在 Impor 里是**注释的开头**，不是整除运算符，写下去会得到 `E2003 表达式缺失`，因为 `print(7 ` 后面就被注释掉、语句提前结束了。想要整除，认准 `div()`。

第 4 章：默认路径 0 次，强制解释器（`IMPOR_RUN_NATIVE=0`）3 次。两条路不一致，所以结论是"别对字符串写 `for`"。

第 5 章：都对得上。5.17.2 在解析阶段统一把方法签名第 0 位的 `self` 摘掉，写不写都同一个答案。（暗号二：**一**）

第 6 章：报 `E1005 empty separator`。按字符拆这条路不通，要在下标上做文章。

第 7 章：根本不跑。类型检查第一关就把它拦下来，输出 `[FAIL] 币 是 sealed 类，不能再被 假币 继承`。

第 8 章：接不住。`乙` 不在 `甲` 的范围里，异常继续往上抛，打印 `运行错误: … 乙: … [E1099]`，退出码 1。

第 9 章：不一样。直接跑报 `E1010 export 只能在模块文件中使用`；被 `import` 时它才是模块，一切正常。（暗号三：**遍**）

第 10 章：51 个。目录里有 52 个 `.impor`，减掉一个调度用的 `__pkg__`。

第 11 章：不一样。那是浮点数实测值，只能看量级，别抄具体数字。

第 12 章：0。无缓冲通道里没有"存着的消息"，`drain` 取到空列表就返回。（暗号四：**就**）

第 13 章：相反。这也正是 `100_eval_order` 这条用例存在的理由。

第 14 章：原生快路径最快，解释器最慢，倍数看 14.2 那张表——别背数字，记住顺序。

第 15 章：5.17.2 起认识（快路径主动退出，C 后端按码点转符号）；旧版上会给你 `stray '\346'`。

第 16 章：**字节不变**。自己编译自己，产物和上一版逐字节相同。（暗号五：**懂**）

第 17 章：待办练命令行参数，成绩报告练 CSV 与排序，词频练字典与 Top N。

第 18 章：≥ 0.5×。注意那是**目标**，不是现状——五轴路线图里的数字是 4.2/4.3 的基线。

第 19 章：仓库根部的 `VERSION` 文件。脚本里不再写死版本号，这也是附录 H.2 第五处。

第 20 章：六个——0 成功、1 运行错误、2 语法错误或文件不存在、3 用法错误、4 构建失败、130 被中断。（暗号六：**了**）

#### 集字卡

六道题的答案末尾各藏了一个字，按顺序抄在这里：

| 暗号 | 一 | 二 | 三 | 四 | 五 | 六 |
|---|---|---|---|---|---|---|
| 藏在 | 第 0 章 | 第 5 章 | 第 9 章 | 第 12 章 | 第 16 章 | 第 20 章 |
| 你抄到的字 |  |  |  |  |  |  |

六个格子填满，连起来读一遍。那句话是作者写给每一个走到最后的读者的：**跑一遍就懂了**。这本书没有捷径，但也不需要天赋，需要的是把每一段代码真的敲一遍、跑一遍、看见它按你想的那样动起来。

#### BOSS 战答案：六处错在哪

| 编号 | 你看到的数 | 正确 | 错因 |
|---|---|---|---|
| ① | 80 | 100 | `arrpop` 是**从原表末尾删掉一个并返回它**，不是"取最大值"。表尾是 80，于是最高分成了 80，而原表被偷偷删成了 5 个数 |
| ② | 88 | 64 | `arrsort` **不改原表**，`分[0]` 还是原来的第一个元素 88。要拿排序结果得用返回值，或者自己循环比 |
| ③ | 84.6 | 83 | 除号 `/` 给的是 float，要整数得用 `div`。而且这行被 ① 污染了：① 删掉 80 后表里只剩 5 个数，分母跟着错 |
| ④ | 4 | 3 | `while k >= 0` 在 k 归零后还会再跑一次（数到 0），3 次变 4 次。要数 3、2、1 就写 `> 0` |
| ⑤ | 2 | 3 | `range(1, 3)` 是 1 和 2，**不含 3**。想数三个人要写 `range(1, 4)` |
| ⑥ | 3 | 4 | 题面是"80 分及以上"，条件是 `> 80`，把正好 80 分的那个人漏了。等号差一个，少一个人 |

修好之后是这份：

<pre style="background:#f4f6f9;border:1px solid #e5e8ec;border-left:3px solid #9db8d8;border-radius:6px;padding:13px 16px;overflow:auto;margin:0 0 18px;font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;line-height:1.65;color:#22282f"><code><span style="color:#8a949e;font-style:italic">// boss_fix.impor</span>
<span style="color:#9b2393;font-weight:600">var</span> 分 = [<span style="color:#b25000">88</span>, <span style="color:#b25000">92</span>, <span style="color:#b25000">79</span>, <span style="color:#b25000">100</span>, <span style="color:#b25000">64</span>, <span style="color:#b25000">80</span>]

<span style="color:#9b2393;font-weight:600">def</span> 总分(表)
    <span style="color:#9b2393;font-weight:600">var</span> s = <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#0b7285">len</span>(表))
        <span style="color:#9b2393;font-weight:600">set</span> s = s + 表[i]
    <span style="color:#9b2393;font-weight:600">return</span> s

<span style="color:#9b2393;font-weight:600">def</span> 最大(表)
    <span style="color:#9b2393;font-weight:600">var</span> 大 = 表[<span style="color:#b25000">0</span>]
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(表))
        <span style="color:#9b2393;font-weight:600">if</span> 表[i] &gt; 大
            <span style="color:#9b2393;font-weight:600">set</span> 大 = 表[i]
    <span style="color:#9b2393;font-weight:600">return</span> 大

<span style="color:#9b2393;font-weight:600">def</span> 最小(表)
    <span style="color:#9b2393;font-weight:600">var</span> 小 = 表[<span style="color:#b25000">0</span>]
    <span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#0b7285">len</span>(表))
        <span style="color:#9b2393;font-weight:600">if</span> 表[i] &lt; 小
            <span style="color:#9b2393;font-weight:600">set</span> 小 = 表[i]
    <span style="color:#9b2393;font-weight:600">return</span> 小

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"① 最高分"</span>)
<span style="color:#0b7285">print</span>(最大(分))

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"② 最低分"</span>)
<span style="color:#0b7285">print</span>(最小(分))

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"③ 平均分（要整数）"</span>)
<span style="color:#0b7285">print</span>(<span style="color:#0b7285">div</span>(总分(分), <span style="color:#0b7285">len</span>(分)))

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"④ 从 3 数到 1，共几次"</span>)
<span style="color:#9b2393;font-weight:600">var</span> k = <span style="color:#b25000">3</span>
<span style="color:#9b2393;font-weight:600">var</span> 次 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">while</span> k &gt; <span style="color:#b25000">0</span>
    <span style="color:#9b2393;font-weight:600">set</span> 次 = 次 + <span style="color:#b25000">1</span>
    <span style="color:#9b2393;font-weight:600">set</span> k = k - <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(次)

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"⑤ 前三名一共几个人"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 人 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">1</span>, <span style="color:#b25000">4</span>)
    <span style="color:#9b2393;font-weight:600">set</span> 人 = 人 + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(人)

<span style="color:#0b7285">print</span>(<span style="color:#0a7d3f">"⑥ 80 分及以上几个人"</span>)
<span style="color:#9b2393;font-weight:600">var</span> 及格 = <span style="color:#b25000">0</span>
<span style="color:#9b2393;font-weight:600">for</span> i <span style="color:#9b2393;font-weight:600">in</span> <span style="color:#0b7285">range</span>(<span style="color:#b25000">0</span>, <span style="color:#0b7285">len</span>(分))
    <span style="color:#9b2393;font-weight:600">if</span> 分[i] &gt;= <span style="color:#b25000">80</span>
        <span style="color:#9b2393;font-weight:600">set</span> 及格 = 及格 + <span style="color:#b25000">1</span>
<span style="color:#0b7285">print</span>(及格)</code></pre>

```text
① 最高分
100
② 最低分
64
③ 平均分（要整数）
83
④ 从 3 数到 1，共几次
3
⑤ 前三名一共几个人
3
⑥ 80 分及以上几个人
4
```

我第一遍花了 41 分钟，卡在 ② 上最久：我一直以为"调了 arrsort 顺序就变了"，其实得接返回值——这个坑我在第 6 章写过一遍，写的时候我还挺得意，轮到自己照样栽。

这六处没一个是"技术难题"，全是"你以为"和"它实际"。全书的重点其实就这一句。

### 附录H 版本与变更索引

这本书写的不是「Impor 是什么」，而是「5.17.2 的 Impor 是什么」，其中 5.17 落地的十一个面向对象关键字是这一版的主角。一字之差，决定了它需不需要每年重写。

结论是：大部分不需要。5.14 到 5.16 只动工具链和文档口径；5.17 是一次真正的语法解冻，但它加的是「新写法」，不是「改旧写法」——5.16 能跑的代码，在 5.17 上一行都不用改。5.17.1 和 5.17.2 两次小版本不改语法，只修「同一份代码在不同后端答案不一样」的事，这正是本书附录 E 新增三条展品的原因。


#### H.1 这本书对应哪个版本

| 项目 | 值 | 说明 |
|---|---|---|
| 教程基线 | 5.17 | 5.17 解冻了面向对象语法（新增十一个关键字）；5.17.1、5.17.2 只修后端不一致，不改语法 |
| 运行时目录 | 目录名可能还叫 `Impor 5.17.0` | 目录名与版本号已经**不保证一致**：打包时目录沿用旧名，程序报 5.17。以 `impor version` 为准 |
| 编辑器 | `Impor编辑器.exe` | 与命令行共用 `impor` 包，图形界面直接调解释器 |
| 平台 | win32 / Python 3.13 | 其他平台差异见第 14 章 |
| 语言能力 | 5.17.2 | 十一个面向对象关键字已落地，见 5.9、7.7–7.10、8.6、9.3；四路后端对 self、中文标识符、求值顺序口径一致（自举那一路除外，见 14.4） |

如果你手上的版本号大于 5.17，先做一件事：跑一次 `impor version`，再翻到本页 H.4 对照。数字对得上，书就能继续用。

#### H.2 已经修正过的八处口径

写这本书的过程中，有八处"文档说行、实际不行"的地方，是被实测推翻后重写的。列在这里，是因为它们最容易被旧资料带偏。

**第一处：同一个表达式，两个结果。**

第 2.5 节原来写"`print(极限 + 1)` 会报 E1012"。这是真的——但只在 `run` 路径下真。图形编辑器和 REPL 走的是任意精度，同样一行代码会算出 `9223372036854775808`。所以现在正文改成了对照表：同一条代码，在解释器命令行、编辑器、`run --big` 下分别是什么结果。

这件事的教训不是"文档错了"，而是"**同一个运行时，不同入口的语义可以不一样**"。判断之前先问自己：我在哪个入口。

**第二处：`--big` 的位置。**

`run 脚本.impor --big` 会静默失效，因为 `--` 之前才是给 Impor 的开关，之后是脚本自己的参数。正确写法是 `run --big 脚本.impor`。第 20.3 节从源码层面解释了原因。

顺带一个坑（现在只剩历史价值）：以前 `check-int` 只检查字面量，不检查运行期溢出，所以它可能给你 PASS，程序跑起来照样溢出。原生版之后这条命令没了，这个坑跟着退场——但"静态检查覆盖不到运行期"这个道理没退场，换到 `impor check` 上一样成立。

**第三处：退出码不止四个。**

第 1 章当时按四个写（0/1/2/3）。5.17 里还有 4（构建失败）和 130（被中断）。全表在 20.6 节。多出来的两个在自动化脚本里很有用，平时不必记。

**第四处：`impor version` 受"联接指错门"影响。**

`impor` 命令转发到 `%LOCALAPPDATA%\Programs\Impor\runtime`，而 `runtime` 是指向真实版本目录的目录联接（junction）。于是会出现一种"版本对不上"：

- 版本目录改了名或换了位置，联接悬空。这时敲 `impor` 得到的不是错误码，而是一句"系统找不到指定的路径"——看着像整个程序坏了，其实只是指错了门。

以前还有第二种，现在没了：联接指对了目录，但目录根部的 `ImporPortable.exe` 是 5.8.0 的旧货，于是 `impor version` 报 5.8.0，而目录里 `VERSION` 写着 5.16.0。原生版砍掉 CPython 入口后 `ImporPortable.exe` 已经不在链路里，这种"一个入口一个版本"的分裂只剩一处还能观测到。

**判据只有一个：`impor version` 与 `runtime\VERSION` 必须是同一个数。** 对不上就 `mklink /J` 重连联接，别去改文件。

顺带一条：`imporc` 不要直接敲。它启动时会去当前目录读 `imporc_args.txt`（编辑器替你写好的参数文件），找不到就报 `E1099 fileread: 无法打开文件`。要编译，用 `impor build`。细节在 1.2 节。

**第五处：发出去的包，版本号是脚本里写死的。**

`tools/pack_release.py` 第 17 行原来是 `VER = "5.14.0"`——一个写死的字符串。仓库都走到 5.17.2 了，它照样打出一个叫 `Impor-5.14.0-Windows-x64.zip` 的包，还把同名旧文件覆盖掉。于是"版本号不可用"这件事，从目录名一路传染到发布件。

修法很土但正确：删掉硬编码，改成读仓库根部的 `VERSION` 文件，`main()` 里先赋值再用。现在打包第一行会打印 `版本: 5.17.2`，这个数字不是人写的，是文件里的。

教训：**凡是"应该跟着别处变"的值，都不该被抄第二遍。** 目录名、发布脚本、文档里的基线版本，全是同一个病的不同部位。

**第六处：没有 `this`。**

7.2 节原来写"`self` 是当前对象的引用，`this` 是它的软关键字别名"，还配了一段 `return this` 的示例。这句话从来没有跑过——真跑起来，`this` 那一行直接 `NameError: 变量 this 未定义 [E1008]`。软关键字别名是别的语言的习惯被顺手抄了过来。现在 7.2 节标题改成了"self（没有 this）"，示例改成 `return self`，并明确写出报错原文。

**第七处：一个 `try` 只能跟一个 `catch`。**

8.2 节原来写"多个 `catch` 从上到下匹配，第一个匹配的生效"，还给了"`catch 甲` 在前、`catch e` 兜底在后"的示例。实测第二个 `catch` 会让解析器在那一行报 `语法错误: 无法解析的记号 'catch' [E2002]`，退出码 2——多分支匹配这件事本身不存在。现在改成：只能一个 `catch`，带类型就只接那一种，要分情况就在块里判断 `e.msg`，或者套两层 `try`。

**第八处：通道的 `drain` 会给你一个空列表。**

12.3 节原来那例子是 `ch.make(0)` 无缓冲通道、`join` 之前就 `drain`，书上印着 `通道求和: 10`，实测是 `0`，退出码 0，一声不响。现在的版本改成 `make(4)` 并且先 `join` 再 `drain`，正文里把这次"印错数字"的过程连同原因一起写了出来——这是这本书里第一个被自己的复跑脚本抓出来的错，抓它的就是 H.3 提到的那套复跑工具。

#### H.3 升级之后怎么维护这本书

不要重写，只做四步：

1. 跑 `impor version`，把新版本号填进 H.1。
2. 翻一遍 CHANGELOG，只挑"影响用户写法"的条目。修 bug、改性能、加子命令，通常不用动书。
3. 把受影响的章节找出来，用新版本重跑那一章的示例。跑不过的，才是真正要改的地方。
4. 在 H.4 表里加一行"哪个版本、改了什么、影响哪几章"。

第 3 步是全部工作的核心。这本书里每个代码块和输出都是在解释器里跑过才写进去的，所以升级后也应该用同样的办法验证——而不是凭印象改数字。

这件事现在有一条命令：`python book_check.py`。它把合并后的 Markdown 里所有 ```impor 块挨个跑一遍，再和紧跟其后的输出块逐字比对，最后写一份 `book_check_report.md`，分成"输出不一致""跑不通""已知差异""跑通但书上没给输出"几类。2026 年 12 月这一版就是它跑出来的：121 个代码块，91 块逐字对上，18 块书里本来就没写输出，9 块属于"故意跑不对"或"输出天生不可比"的已知差异（溢出示意、`sealed` 反例、耗时浮点数这类），3 块的"输出"其实是一条命令行。**第一轮跑出来时并不是这样：有 3 块数字对不上、7 块跑不通**，逐条查下去，查出了第六、七、八处，也查出 9.2、9.4 那几个模块示例一直是"按文件名落盘才跑得起来"的判定问题。

用法要点：默认强制走解释器（`IMPOR_RUN_NATIVE=0`），这样每块几百毫秒，一分钟能扫完；想连原生路径一起验就加 `--native`，会慢十倍。`--limit 20 --offset 40` 可以分段跑，`--only 3.2` 只跑某一节。

这就是这本书的体检表，最近一次的结果：

| 项目 | 数量 | 说明 |
|---|---|---|
| 代码块总数 | 121 | 合并后的 Markdown 里所有 ```impor 块 |
| 逐字对上 | 91 | 输出与书上完全一致 |
| 跑通、书上本来没给输出 | 18 | 片段式示例，只为说明写法 |
| 已知差异 | 9 | 故意报错的示范（溢出示意、`sealed` 反例等），或输出天生不可比（耗时浮点数） |
| "输出"其实是一条命令 | 3 | 例如 `impor doc`，只验代码能跑 |
| 对不上或跑不通 | **0** | 这一栏是唯一值得紧张的 |

#### H.4 版本变更速查

| 版本 | 与教学相关的点 | 影响章节 |
|---|---|---|
| 5.14 | 语法冻结线，教学稳定版；编辑器与 `run` 的整数语义不同 | 2.5、附录E 展品 01 |
| 5.16 | 自举链路补齐；错误码收敛到 30 个；目录名与实际版本对齐；PATH 启动器 `runtime` 联接改指 5.16.0，`impor-ide` 快捷方式同步修正 | 第 1 章、第 19 章、附录D、附录H.2 |
| 5.17.0 | 十一个面向对象关键字落地：契约层、可见性、`namespace`、`with`、`yield`；发布线版本号与目录名同步到 5.17.0；便携版打包补上 `impor/std`，`impor run` 不再报 E1015；原生后端对 `namespace`/`with`/`yield` 明确拒绝并以退出码 3 结束 | 5.9、7.7–7.10、8.6、9.3、附录A、附录D、第 1 章 |
| 5.17.1 | 修三处"三个后端不是同一门语言"：缓存键、实参求值顺序、`print` 时序；`new A().方法()`、父类类字段继承、interface 假警告、`impor native` 的类型门禁一并收口；conformance 增加第四路 `--native` | 附录E 展品 14、22、新展品 25；14.4、16.5 |
| 5.17.2 | `self` 写不写都同一个答案（解析阶段统一摘掉方法签名第 0 位）；中文标识符能编译了（快路径主动退出、C 后端按码点转符号）；自举编译器认类型注解（语句级 `var`、类/struct 字段、预扫描参数计数三处）；发布脚本改为从 VERSION 读版本号；conformance 新增 `100_eval_order` | 2.4、7.2、14.4、16.4、附录E 展品 26、27、附录H.2 |
| 5.17.2+（12-06 修复批） | 规范落地：`spec-5.17.2` 与 `errors.md` 上线，12 项已知偏差修掉 9 项（类继承静默失效、大整数字面量误读、`type(null)` 三端一致、单行 `if` 跨行 `else`、调试断点、`num()` 文案、`TypeError` 前缀重复、EOF 行号 9999、过期测试说谎）；报错改为五项必填，`error_audit.py` 20 条探针审计 | 第 21 章、附录D |
| 5.17.2+（12-06 性能批） | `fastc` 纯 C 前端：25,600 行 0.39 秒（原 15.3 秒）；解释器四轮，L3 对 L0 754.7 倍；常驻进程与并行解析两条路实测无效，也写进文档 | 第 22 章、14.1 |
| 5.17.2+（12-06 系统语言） | S0 ELF 在真 Linux 跑通（`exit_group` 是 231 不是 233）；S3 裸机档 5,024 字节；S4 `std.os` 14 内建；S5 120 行 Impor 写的 ELF 加载器；内核 4 KB 页粒度与 CR0.WP | 第 23 章、附录U |
| 5.17（12-09 原生闭环） | 原生 x64 后端自举闭环：`imporc.exe` → `bootstrap\pe_gen.exe`（709,120 字节）→ `foo.exe`（hello 实测 8,704 字节，代码 223 字节），三步里没有 Python、没有 C 编译器；PE32+ 单节 8,192 字节，只导入 kernel32 三个函数；`imporc` 有固定点，编自己两次字节相同 | 第 24 章、14.1、附录U |
| 后续 5.x | 只修 bug，不改语法 | 理论上无需改动 |

注意第二行：**"目录名和版本号对得上"这件事，只对 5.17.0 那一次成立。** 之前文件夹叫 5.6.0、程序说 5.14.0；5.17.0 短暂对齐过；到 5.17 又断开了——目录名还停在 `Impor 5.17.0`，程序报 `5.17`。这不是倒退，是提醒：目录名从来只是人起的名字，判版本只认 `impor version`。第 1 章那段踩坑故事因此改了写法，教的不是"它们会一致"，而是"永远别信文件夹名"。

#### H.5 什么时候才需要改书

不是所有更新都值得动笔。三条判据，满足任意一条才改：

- 同样的代码，在新版本里输出不一样了。
- 某个命令、参数、错误码被改名或删除。
- 书里的某个"最佳实践"被新版本变成了错误做法。

反过来，加子命令、提性能、修一个你从没遇到过的 bug——这些都不用改。书写给读者的，不是写给 CHANGELOG 的。

最后一句提醒：这本书记录的每一个数字都有出处，包括那个 126 KB 的 exe、那个 145 倍的差距、那个 30 个错误码。如果你在新版本里发现某个数字对不上，先别改书，先用命令复跑一遍——很可能不是书错了，而是你跑的是另一个入口。第 20 章讲的就是这件事。


### 附录I 术语人话表

这不是术语表，是翻译表：把书里的词翻成你本来就懂的话。看不懂某一节时，先来这儿查那个词，再回去读，通常就通了。

先给一张比方总表，全书统一用这一套，不会换说法。

| 概念 | 比方 | 一句话 |
|---|---|---|
| 变量 | 贴标签的盒子 | 名字是标签，值是盒子里装的东西 |
| 函数 | 菜谱 | 参数是食材，`return` 是端出来的菜 |
| 列表 | 一排带编号的格子 | 编号从 0 开始 |
| 字典 | 带标签的抽屉 | 用键找值，不用记位置 |
| 类 / 对象 | 户型图 / 盖好的房子 | 一张图可以盖很多套 |
| 模块 | 工具箱 | `use` 是倒在桌上，`import as` 是整箱搬 |
| 异常 | 火警 | `try` 是可能有火的房间，`catch` 是消防员 |
| 循环 | 传送带 | 每送来一个，做一遍 |
| 条件分支 | 岔路口 | 按条件选一条路走 |
| 终端 | 对讲机 | 你说一句，它做一件，回一句 |
| 路径 | 地址 | 从盘开始，一层层往下 |

下面是逐词表。查的时候只读第二列，看不懂再读第三列。

| 词 | 一句话人话 | 比方 | 主要在哪一章 |
|---|---|---|---|
| 程序 | 写给电脑的一串指令，让它照着做 | 菜谱 | 全书 |
| 代码 | 人写的程序文本 | 手写的菜谱 | 全书 |
| 源文件 | 存代码的文件，扩展名 `.impor` | 那本菜谱本子 | 1 |
| 运行 | 让电脑照着代码做一遍 | 照着菜谱做菜 | 1 |
| 解释器 | 一行一行读代码、立刻执行的程序 | 边看菜谱边做的厨师 | 1 |
| 编译器 | 先把整份代码翻成机器指令，再执行 | 先译成另一种语言再交给厨师 | 1 |
| 终端、命令行 | 你敲命令的那个黑窗口 | 对讲机 | 0 |
| 路径 | 文件在电脑里的地址 | 快递地址 | 0 |
| 当前目录 | 窗口此刻站在哪个文件夹 | 你站的位置，相对路径从这儿算 | 0 |
| 命令 | 敲进终端的一句话 | 对讲机里的一句指令 | 0 |
| 参数 | 命令或函数后面跟着的补充信息 | 点菜时说的配料要求 | 0、5 |
| 变量 | 有名字的盒子，里面装一个值 | 贴标签的盒子 | 2 |
| 值 | 盒子里装的东西 | 盒子里的东西 | 2 |
| 类型 | 值属于哪一类（数字、文字、真假……） | 东西的材质 | 2 |
| 字符串 | 一串文字，用引号包起来 | 一张写着字的纸条 | 2 |
| 整数 / 浮点数 | 不带小数 / 带小数的数 | 整块砖 / 半块砖 | 2 |
| 布尔 | 只有真和假两个值 | 开关 | 2 |
| 表达式 | 能算出一个值的式子 | 一道算术题 | 3 |
| 语句 | 一行让程序做事的指令 | 一道工序 | 1 |
| 注释 | 写给人看、程序不执行的字 | 贴在机器上的便签 | 1 |
| 函数 | 一段有名字、能反复使用的代码 | 菜谱 | 5 |
| 调用 | 让函数执行一次 | 照菜谱做一次 | 5 |
| 返回值 | 函数交回来的结果 | 端出来的菜 | 5 |
| 作用域 | 一个名字能被看见的范围 | 房间的墙 | 5 |
| 全局 / 局部 | 全场都能看见 / 只在函数里能看见 | 大厅的公告 / 房间里的便签 | 5 |
| 条件分支 | 按条件走不同的路 | 岔路口 | 4 |
| 循环 | 把同一段事重复做 | 传送带 | 4 |
| 列表 | 按顺序排好的一串值 | 一排带编号的格子 | 6 |
| 字典 | 用键找值的容器 | 带标签的抽屉 | 6 |
| 索引 | 格子上的编号，从 0 开始 | 门牌号 | 6 |
| 类 | 一类东西的图纸 | 户型图 | 7 |
| 对象、实例 | 照图纸做出来的一个具体东西 | 盖好的房子 | 7 |
| 字段 | 对象里存的数据 | 房子里的家具 | 7 |
| 方法 | 对象能做的动作 | 房子里能做的事 | 7 |
| 继承 | 子类沿用父类的东西 | 房型升级 | 7 |
| 接口 | 只写"必须会什么"的清单 | 岗位要求 | 7 |
| 抽象类 | 不能直接用的半成品图纸 | 没封顶的楼 | 7 |
| 可见性 | 谁能碰这个字段或方法 | 门上的权限牌 | 7 |
| 模块 | 一个可以被别人用的代码文件 | 工具箱 | 9 |
| 导入 | 把别处的代码拿来用 | 借工具 | 9 |
| 标准库 | 语言自带的工具箱 | 随箱附赠的工具 | 10 |
| 命名空间 | 在文件里隔出来的一个小房间 | 抽屉里的分隔盒 | 9 |
| 异常、错误 | 程序中途出的问题 | 火警 | 8 |
| 抛出 | 主动报告一个问题 | 拉响警报 | 8 |
| 捕获 | 接住问题并处理 | 消防员到场 | 8 |
| 调试 | 找并修掉问题 | 查漏水 | 全书 |
| 报错 | 程序或工具告诉你哪不对的文字 | 体检报告单 | 0 |
| 测试 | 用固定输入验证行为对不对 | 出厂质检 | 13 |
| 版本 | 这套软件的第几版 | 书的第几版 | 1 |
| PATH | 系统找命令时翻的目录清单 | 通讯录 | 1 |
| 后端 | 同一门语言的另一种执行方式 | 同一份菜谱的不同厨房 | 14 |
| 编译 | 把代码变成可执行文件 | 把菜谱做成成品菜打包带走 | 13 |

### 附录J 读报错课

新手不是不会写，是不会读红字。这一课只有一条口诀，十条例子。

**口诀：先看行号，再看 `^` 指的词，最后看"为什么"和"修复"。**

行号告诉你哪一行；`^` 告诉你这一行的哪一段；最后两行告诉你它为什么不高兴、你该怎么改。剩下的英文可以暂时不管。

十条必撞的，按疼痛程度排。

**01｜括号少一个或多一个**

```
impor: 语法错误: 第10行 列10: 无法解析的记号 ')' [E2002]  · n4.impor
  10 │         raise 坏了()
     │          ^^^^^^^^
```

它在说什么：这个 `)` 来路不明，解析器接不上。
怎么办：从 `^` 往左找最近的 `(`，看是不是少了个逗号或者多了一层括号。注意 `raise 坏了()` 这种写法本身也不对——`raise` 后面跟的是异常类型，不是函数调用。

**02｜拿文字去加数字**

```
运行错误: 第2行: TypeError: 不能将字符串与数字相加（请用 to_str() 显式转换） [E1002]
  2 │ print("年龄" + 年龄)
    │ ^
```

它在说什么：`"年龄"` 是文字，`年龄` 是数字，Impor 不做自动转换。
怎么办：写 `print("年龄" + to_str(年龄))`。想一句"谁是文字谁是数"，八成就能改对。

**03｜名字没定义**

```
运行错误: 第2行 列7: NameError: 变量 mathx 未定义 [E1008]
```

它在说什么：这个名字在当前位置看不见。
怎么办：三种可能——拼错、没声明（漏了 `var`）、或者它在别的范围里（方法里漏写 `self.` 是最常见的）。

**04｜参数个数不对**

```
impor:   [FAIL] 类型 g2.impor:4:1 打招呼 需要 1 个参数，实际 0 个
```

它在说什么：菜谱要一样食材，你什么都没给。
怎么办：按定义补齐；多给也是同样的报错（`实际 2 个`）。

**05｜模块找不到**

```
impor: 运行错误: 第1行: ModuleNotFound: 模块 std.mathx 未找到 [E1015]
```

它在说什么：它去翻了该翻的目录，没找到这个模块。
怎么办：先确认模块名拼对；再确认你站在正确的目录；最后确认版本（旧便携版缺 `std`，5.17.0 起已随包内置）。

**06｜继承了不该继承的类**

```
impor:   [FAIL] 类型 d3.impor:4:1 币 是 sealed 类，不能再被 假币 继承
```

它在说什么：这个类被作者封死了，不许有子类。
怎么办：换组合（把币当字段放进去），而不是继承。

**07｜覆盖的方法名写错了**

```
impor:   [FAIL] 类型 e3.impor:6:10 B.h 标了 override，但基类里没有同名方法（写错名字就是这里报）
```

它在说什么：你说要覆盖，但父类里没有这个名字。
怎么办：对照父类的方法名逐个字母抄；这正是 `override` 存在的意义。

**08｜伸手拿了私有的东西**

```
impor:   [FAIL] 类型 d4.impor:15:8 余额 是 账户 的 private 成员，只能在类内部访问
```

它在说什么：这个字段标了私有，外面不能直接读。
怎么办：让类自己提供方法（比如 `查()`），别绕过它。

**09｜答应了接口却没做完**

```
impor:   [FAIL] 类型 e1.impor:5:1 方 声明 implements 形状，但没有实现：周长
```

它在说什么：清单上写了要会周长，你没写。
怎么办：照报错点名的方法补上；名字要一字不差。

**10｜想造一个抽象的东西**

```
impor:   [FAIL] 类型 e2.impor:4:9 动物 是抽象类，不能 new；new 它的具体子类
```

它在说什么：图纸不完整，不能直接盖房。
怎么办：`new` 它的具体子类。

最后一条元规则：报错看不出名堂时，先确认两件事——**你站对目录了吗？版本对得上吗（`impor version` 与 `runtime\VERSION`）？** 新手一半的"诡异报错"，根子都在这两件事上。


### 附录K 三次印错，三次改对

这本书不是一次写对的。有三处是印出来、被复跑脚本抓出来、再改回去的。把它们原样留在这里，比任何"最佳实践"都诚实——**书上写的每一个数字，都应该有人真的跑过它。**

**第一次：`this` 是不存在的**

旧写法（7.2 节，原样保留）：

> `self` 是当前对象的引用，`this` 是它的软关键字别名。两个人写同一份代码时容易一人一个，建议团队统一用 `self`。

当时配的示例用 `return this` 把对象自己交出去，还写了"可以链式调用"。听起来很合理，因为 C++、Java、C# 都是这样。

报错原文：

```
impor: 运行错误: 第7行 列8: NameError: 变量 this 未定义 [E1008]
  为什么： Impor 不做隐式全局：名字必须先用 var / const / def / import 声明，之后才能使用。
```

新写法：标题改成「self（没有 this）」，示例改成 `return self`，并把这个报错原文贴进正文。链式调用依然成立——`self` 就是个普通值，能被返回。

教训：**"别名"这种设定最容易被顺手抄进来**，因为它不用改代码结构，看起来只是换个拼写。判定标准只有一条：跑一遍。

**第二次：一个 `try` 只能跟一个 `catch`**

旧写法（8.2 节，原样保留）：

> 多个 `catch` 从上到下匹配，第一个匹配的生效，后面的不再执行。所以顺序很重要：具体的异常放前面，兜底的 `catch e` 放最后。

这个说法在 Python、Java、C# 里都对，于是被当成"通用常识"写了进去，还配了一段"`catch 甲` 在前、`catch e` 兜底在后"的示例。

报错原文：

```
impor: 语法错误: 第7行 列1: 无法解析的记号 'catch' [E2002]
  7 │ catch e
```

新写法：明确写"一个 `try` 只能跟一个 `catch`"，带类型就只接那一种，要分情况就在块里判断 `e.msg`，或者套两层 `try`。

教训：**多分支匹配不是语法糖，是解析器的结构决定的能力。** 抄语义可以，抄结构不行。

**第三次：通道求和，书上印 10，实际 0**

旧写法（12.3 节，原样保留）：`ch.make(0)` 无缓冲通道，`join` 之前就 `drain`，书上印着 `通道求和: 10`。

实跑输出：

```
通道求和: 0
```

新写法：改成 `ch.make(4)`，先 `join` 再 `drain`，并把这次印错的过程写进正文。原因很简单：无缓冲通道里一刻也没有"存着的消息"，`drain` 取到空列表就返回，主线程接着打印 0，生产线程还在那边阻塞着等发送。**退出码 0，一句警告都没有。**

教训：并发的例子最不能靠推演。只要涉及线程、通道、时序，就必须真跑，而且要跑不止一次。

三件事合起来是一句话：**这本书的每一个输出都该有出处。** 出处在 `book_check.py` 里，跑一遍就知道我有没有骗你。


### 附录L 成就墙

自测工具除了盖章，还有一张成就表。打完一章，它在结算最后自动判一次；想看全貌就单独跑一条命令：

```
impor run 自测.impor 成就
```

十一个成就，最后两个是隐藏的——条件写在下面，但你可以选择先不看。

| 编号 | 成就 | 解锁条件 |
|---|---|---|
| 01 | 开卷有益 | 跑一次判卷，哪怕一题没做 |
| 02 | 破零 | 至少答对一题 |
| 03 | 盖章人 | 拿到第一枚章（一章五题全对） |
| 04 | 三连 | 连续三章满分 |
| 05 | 五连 | 连续五章满分 |
| 06 | 半程 | 十枚章 |
| 07 | 满墙 | 二十枚章 |
| 08 | 加练通关 | 加练十三题全对 |
| 09 | 一字不差 | 一百题全对 |
| 10 | 不翻答案 | 一百题全部自己答完，一次没开答案模式（隐藏） |
| 11 | 跑一遍就懂了 | 满墙 + 加练全过（隐藏，两项都做到才出现） |

三条规则值得说清楚：

一、**成就不存档。** 只算这一次判卷的结果。关掉窗口就归零，想再解锁一次就再答一次。这不是偷懒，是故意的——成就是路标，不是奖杯柜。

二、**"连续"指的是判卷顺序。** 用 `全部` 一次判二十章，"三连"就是从第 1 章开始连着三章满分；单章判的话，只有你连续判的三章都满分才算。

三、**"不翻答案"只认本次运行。** 一旦用了 `答案` 模式，这一轮就不会解锁它；下次干净地重新跑一遍还可以拿。

写这套东西的原因是：一百题很难一口气做完，而人需要中途有点回声。章是"这一章可以放下了"，成就是"你已经走了这么远"。两个都不影响你学没学会，但会让你愿意多坐十分钟。

最后一句：**别为了刷成就去刷题。** 成就列表只有十一行，这门语言有二十章，值得你花时间的是后者。

补一句：网页版自测（`自测.html`）比命令行版多一项隐藏成就「彩蛋猎人」——页面里藏着五枚几乎看不见的小点，点中就算收集。它和书里的二十个彩蛋各算各的，两边都没做完也不欠谁。

### 附录M 人物志

这本书里出现过的人，除了我，都是化名；事是真的，代码是真跑过的。时间久了你会记不住谁是谁，所以留一页档案。

| 人 | 一句话性格 | 名场面 | 他说过最狠的一句 |
|---|---|---|---|
| 我 | 嘴硬，但每次都被自己的代码打脸 | 第 1 章，为版本号删了三次安装 | "先问程序，别问文件夹。" |
| 老周 | 老师，话不多，一开口就到你痛处 | 第 1 章让我们把上周作业重跑一遍 | "三个结果，就说明你们三个都没搞清自己在跑什么。" |
| 阿哲 | 热心、手快、不看文档 | 第 2 章自告奋勇做班级信息卡，被退回三次 | "能跑就行。"（他后来再没说过这句） |
| 小满 | 谨慎，凡事先问"边界在哪" | 12.3 盯着通道容量问了一句"0 是什么意思" | "0 不是'小'，0 是没有。" |
| 老解 | 老派，喜欢从源码里找答案 | 16.4 自举第一次字节不变那天 | "别庆祝，再跑一遍。" |
| 苏老师 | 乡镇小学教师，32 位旧机，用抽签治"不公" | 番外二，名单第 37 行 | "机器会骗人，名单不会。" |
| 陆师傅 | 网吧夜班，用 exe 交作业的门外汉 | 番外三，发现打印顺序对不上 | "你这程序，两次跑得不一样。" |
| 阿澄 | 不写代码的人，只有一个具体的问题 | 番外一，医院六楼靠窗 | "能不能让电脑每天说一句不一样的话？" |

八个人，八种错法。你迟早会在自己身上看见其中一个。

### 附录N 黑历史时间线

这本书最不像教程的一页。按时间排，全是翻车。

| 阶段 | 出了什么事 | 当时我怎么想 | 后来怎么发现的 |
|---|---|---|---|
| 5.6 装环境 | 文件夹写 5.6，程序说 5.14，我以为下错了版本，删了重装三遍 | "肯定是包坏了" | 第三遍才想到跑 `version` 问程序 |
| 3.3 算除法 | 书写着 `7 / 2` 得 3，其实是 3.5 | "整数除整数当然是整数" | 复跑脚本把整章输出对了一遍 |
| 7.2 面向对象 | 通篇教 `this`，实测报 `E1008 变量 this 未定义` | "文档里明明有" | 学生照抄报错，截图发我 |
| 8.2 异常 | 写"多个 catch 从上到下匹配"，实测第二个 catch 直接 `E2002` | "Python 就是这么写的" | 同上，报错原文摆在那儿 |
| 12.3 并发 | 无缓冲通道先 `drain`，书上印"通道求和: 10"，实测 0 | "并发嘛，看运气" | 换 `make(4)` + 先 `join` 才稳定出 10 |
| 5.17 工具链 | 中文类名让 gcc 报 `stray '\'`，一整天才定位到编码 | "编译器有问题" | 把类名改成英文，立刻好了 |
| 5.17.2 求值顺序 | `print(报数(1), 报数(2))` 两条路顺序相反 | "顺序无所谓吧" | 写了 `100_eval_order` 用例把它钉住——至今在这条路上还是红的 |

规律很清楚：**每一次翻车，都不是因为不会，是因为"我以为"。** 而每一次发现，都不是靠聪明，是靠真跑。

### 附录O 一句话惹毛编译器

有些报错，一句话就够。下面八条是本机 5.17.2 实测，字符数不含行尾换行。

| 错误码 | 最短代码 | 字符 | 它说的话 | 怎么修 |
|---|---|---|---|---|
| E2002 | `?` | 1 | 无法解析的记号 '?' | 一个问号不是语句，删掉或者写成 `if` 判断 |
| E1008 | `x` | 1 | NameError: 变量 x 未定义 | 先 `var x = ...`，Impor 不做隐式全局 |
| E2002 | `var` | 3 | 期望ID，得到 '' | 关键字后面必须跟名字 |
| E2003 | `var x=` | 6 | 表达式缺失（该处需要一个值或表达式） | 等号右边补值，或者先只声明 |
| E1004 | `d["b"]`（`d` 里只有 `"a"`） | 6 | KeyError: 字典键不存在 | 先判 `"b" in d`，或给默认值 |
| E1005 | `strsplit("abc", "")` | 21 | ValueError: empty separator | 空串不能当分隔符，要逐字符请用下标 |
| E1015 | `use std.zzz` | 11 | ModuleNotFound: 模块 std.zzz 未找到 | 跑 `impor check-imports` 核对路径，别猜模块名 |
| E1012 | `print(9223372036854775807 * 2)` | 33 | 整数溢出：超出 64 位有符号整数范围（乘法） | 整数只有 int64 一档，要任意精度加 `--big` |

两点值得记住：

一、**最短的报错只要一个字符。** `?` 和 `x` 都是 1 个字符，一个卡在解析（E2002），一个卡在运行（E1008）——同一个长度，两种命运。这说明"短"不等于"简单"。

二、**报错的第一行永远是最重要的。** 八条里每一条的首行都直接给了错误码和原因，后面的"为什么""修复""文档"是给你确认用的，不是必须先读的。

擂台规则，想破记录就照这个来：一行代码、只崩一次、字符数不含换行、本机 5.17.2 复现。破了我也不改榜——你自己知道就行。

### 附录P 如果 Impor 是一个人

我试着把它写成一个人，因为它的脾气实在太清楚了。

**它倔。** 你觉得 `this` 顺口，它偏不认，只认 `self`；你想写两个 `catch` 分支，它直接拒绝，一个 `try` 只准跟一个。它不是不知道别的语言怎么写，是不想变成那样。

**它爱面子。** 报错一定写全：错误码、行列、`^^^^` 指到哪一列、为什么、怎么修、文档在哪。宁可一次说四十行，也不肯只丢一句"出错了"。

**但它从不骗人。** 这是它最值钱的地方。它给不了的，它会明说——字符串 `for` 不给就不给，只是它没提前告诉你；整数只有 int64 一档，超了就说超了。真正伤人的从来不是"我不支持"，是"我假装支持"。

三段对话，都是真事。

> **问：为什么没有 `this`？**
> 它：名字只有一种写法，你就不用记两种。
> **问：可别的语言都有。**
> 它：别的语言还允许你把变量名拼错三次才报错。

> **问：一个 `try` 只能一个 `catch`，太不灵活了吧？**
> 它：你想分情况，就在块里判 `e.msg`。
> **问：那多写几行。**
> 它：对，但那几行是你的，不是我的魔法。

> **问：`for c in "abc"` 一次都不执行，你不觉得这很过分吗？**
> 它：（沉默）
> **问：……你在修吗？**
> 它：在修。修好之前，你先用下标。

最后这段最像它：**它有 bug，但它不装没有。**

如果你要跟它长期相处，记住一句话：它不会因为你会不会而改变，它只会因为你怎么写而回应。你写得越具体，它回得越具体。

一句话性格表，供你在写代码前先想一下它要怎么接：

| 写法 | 它的性格 | 翻成人话 |
|---|---|---|
| `finally` | 记性好，但只在出门时算账 | 不管怎么离开 try 块，这块都执行（`defer` 本该也这样，但它没实现） |
| `sealed` | 有原则，认死理 | 到这儿为止，别再继承（目前只有约定，没有强制） |
| `export` | 内向，不主动说话 | 只给别人用，自己不运行 |
| `var` | 讲究先来后到 | 没声明过的名字，一个字都不认 |
| `set` | 改主意必须打报告 | 想改已有变量，得明写 `set` |
| `div` | 说话留半句 | 只给商的整数部分，小数直接丢掉 |
| `arrsort` | 不客气，动手不打招呼 | 直接改你给的列表，还回一个 None |
| `arrpop` | 不客气，动手不打招呼 | 直接从原表末尾删掉一个，还给你 |

### 附录Q 两条路的分叉表

Impor 有两条常用的执行路径：默认的原生快路径，和 `IMPOR_RUN_NATIVE=0` 强制走的解释器。同一份源码，两条路给的答案不一定一样——这不是传闻，是下面这张表。

| 现象 | 默认（原生快路径） | 解释器（`IMPOR_RUN_NATIVE=0`） | 哪条是准的 |
|---|---|---|---|
| `for c in "abc"` 循环几次 | **0** 次 | **3** 次 | 解释器对，默认路径错。所以别对字符串写 `for` |
| `print(报数(1), 报数(2))` 输出顺序 | 第 1 句、第 2 句、`1 2` | 同左，完全一致 | 5.17.1 起两条路已统一，都算对 |
| 方法签名里写不写 `self` | 同一个答案 | 同一个答案 | 5.17.2 起不再有分歧 |
| 中文标识符 | 能跑 | 能跑 | 5.17.2 起不再有分歧 |
| `len("abc")` | 3 | 3 | 都算对——这也是字符串 `for` 那件事最气人的地方 |

表格只有五行，但读法比数字重要：**前四行里已经修好的，写书时要标版本；没修好的，要标"别用"。** 一条分叉如果只写"已知差异"而不写哪条对，等于没写。

一个容易误会的例子：`ch.make(0)` 之后在 `join` 之前 `drain`，求和得 0。这**不是**两条路不一致，两条路都给 0——那是无缓冲通道本来的语义，是这个例子写错了，不是语言翻了车。区分"分叉"和"我写错了"，是这一页唯一的用处。

#### 我还没搞清的三件事

写在这儿不是谦虚，是这三件事我真的没弄明白。谁要是复现了，欢迎告诉我。

**一、为什么允许 `len` 说 3、循环 0 次。**
这不是"实现没跟上"，是实现有意识地在字符串上让 `for` 什么都不做，同时 `len` 又老老实实给 3。两个数字互相矛盾，程序一声不响，退出码 0。我能描述它，但我说不清设计上为什么不干脆报个错——报错至少不会让人写错还不自知。

**二、那一次数出 2 的循环。**
终章 BOSS 战里有一段 `for c in "阿哲"`，我写的时候它数出 **2**。把同一段抽成小文件单独跑，是 **0**；把 boss.impor 删到只剩这几行，还是 **0**。所以那次 2 是环境、是缓存、还是我漏看了什么，我没找到条件。这条就挂在这儿，作为"作者也有可能看错"的证据。

**三、负数那两套规矩为什么没统一。**
`div(-7, 2)` 是 `-4`（向负无穷取整），`-7 % 3` 是 `-1`（余数跟着被除数走）。两个都对，都能自圆其说，但放在一起学的人会绕晕：一个往下走，一个跟着符号走。它们各自没错，**合起来不像一个人定的**。

三件事写出来的意义不在答案，在于：一本书如果处处都"已解决"，你就分不清哪句可信、哪句是作者没验证。

### 附录R 一页纸速查

考试前、交付前、半夜改 bug 前，看这一页就够。建议打印出来，A4 竖版正好一页。

**四个必会命令**

| 想干什么 | 敲什么 |
|---|---|
| 跑 | `impor run 脚本.impor` |
| 只想看看语法对不对 | `impor check 脚本.impor` |
| 交给别人 | `impor build 脚本.impor`（出 exe） |
| 问版本 | `impor version` |

**退出码**

`0` 成功 ｜ `1` 运行错误 ｜ `2` 语法错误或文件不存在 ｜ `3` 用法错误 ｜ `4` 构建失败 ｜ `130` 按了 Ctrl+C

**语法骨架**

```text
var 名 = 值          // 第一次声明
set 名 = 新值        // 改已有变量，必须写 set
const 名 = 值        // 之后不许改
def 函数(参数)       // 函数，靠缩进分块，不写冒号
if 条件 / elif / else
for i in range(0, n)   // 0 到 n-1，不含 n
while 条件
match 值 / default
class 名(父类) / struct / enum
try / catch e / finally
with 表达式 as 名      // 出块时一定调 __exit__
// 这是注释，不是整除
```

**常用内建**

`len` `str` `type` `div` `range` `fileread` `filewrite` `fileexists` `filesize` `json_encode` `json_decode` `split` `trim` `arrsort` `arrpop` `arrappend` `arrinsert`

两条最贵的经验：`arrsort` **改**原表且返回 `None`，`arrpop` 改原表，`arrinsert` / `arrremove` / `arrrev` 不改。

**常用子命令**（`impor help` 里能看到的这些）

`new` `fmt` `lint` `check-imports` `check` `run` `build` `compile` `ir` `repl` `editor` `test` `bench` `teach` `doc` `explain` `ast` `tokens` `pkg` `native` `doctor` `version` `help`（实跑 `impor help` 抄下来，一共 23 项；`run-dbg`、`list-modules`、`syntax`、`reload`、`lsp`、`mem` 这些旧命令没有原生实现）

**报错四段式**：错误码 → `^^^^` 指到哪一列 → 为什么 → 修复。看不懂错误码就 `impor explain E2003`。

### 附录S 读者实验田

这一页留给你。三个空位，写满一个算一个。

**一、我踩的坑**

```text
日期：
我写的：
我以为会：
实际打印：
为什么：
```

**二、我发现的一条**

```text
日期：
现象：
怎么复现（三步以内）：
我的猜测：
```

**三、我交出去的第一个 exe**

```text
日期：
程序做什么：
给了谁：
对方电脑有没有 Python：
双击之后的结果：
```

写满这三格，你就不是这本书的读者了，是它的下一个作者。

### 附录T 术语中英对照

书里那些硬词，第一次出现的位置都标在右边。记不住中文没关系，认得出英文就行——报错、文档、源码里出现的都是英文。

| 词 | 英文 | 一句人话 | 首次出现 |
|---|---|---|---|
| 值类型 | value type | 直接揣在兜里的东西，复制一份不影响原件 | 2.1 |
| 装箱 | boxing | 把简单数字包成一个"对象"再传，方便但慢 | 14.5 |
| 单态化 | monomorphization | 针对每种类型各生成一份专用代码，换来速度 | 14.5 |
| 栈分配 | stack allocation | 用完自动消失的内存，最快，但不能留到函数外面 | 14.5 |
| 垃圾回收 | GC（garbage collection） | 定期派人来收没人用的内存，省心但不准时 | 2.4 |
| 裸指针 | raw pointer | 直接拿着地址去读写，快，也容易炸 | 五轴路线图 |
| 确定性析构 | deterministic destruction | 到点就一定执行清理，不靠"等会儿" | 五轴路线图 |
| 协程 | coroutine | 能中途停下、回头接着跑的函数 | 12.5 |
| M:N 调度 | M:N scheduling | M 个任务压在 N 个核上排队跑 | 12.5 |
| 结构化取消 | structured cancellation | 父任务取消，子任务跟着一起收摊 | 12.5 |
| 中间表示 | IR（intermediate representation） | 源码和机器码之间那层"半成品代码" | 16.2 |
| 静态单赋值 | SSA | 每个变量只赋值一次，方便编译器算账 | 五轴路线图 |
| 提前编译 | AOT（ahead-of-time） | 先编译成 exe 再跑 | 14.1 |
| 外部函数接口 | FFI | 让自己的语言去调别人写好的函数 | 15.1 |
| 一致性测试 | conformance | 同一份用例在每条路上跑，结果必须逐字节一样 | 14.4 |
| 调试信息 | DWARF / CodeView | 让调试器知道哪一行对应哪条指令 | 五轴路线图 |
| 内存检查器 | sanitizer | 专门抓越界和野指针的探子 | 五轴路线图 |

这些词够用了。看源码时遇到别的，先 `impor doc 关键字` 或者 `impor explain 错误码`，别硬猜。

---

### 附录U 5.17 收官：三条线，一张表

书到第 23 章为止，讲的都是"人怎么用这门语言"。这一页讲的是"这门语言在 2026 年 12 月这一周，又往前走了多远"。

一句话总结：**这一周没有加语法，只把三件长期欠着的事做完了——立规矩、提速度、下到硬件。**

#### U.1 第一条线：立规矩

| 做出来的东西 | 是什么 | 为什么重要 |
|---|---|---|
| `docs/spec-5.17.2.md` | 1241 行规范版文档，条款分 MUST / MAY / DEVIATION 三档 | 从此能判定"是实现错了"还是"程序错了"，吵架有第三方 |
| `§8 已知偏差` | 12 项实测偏差，逐条记"现状 + 何时修" | 承认自己没做到，比假装做到了有用 |
| `docs/errors.md` | 错误码手册，编号不复用、含义不改变 | 错误码从"顺手编的号"变成契约 |
| 报错五项必填 | 位置 / 为什么 / 修复 / 错误码 / 文档锚点 | 报错是产品的一部分，写烂了算缺陷 |
| `tools/error_audit.py` | 20 条真实 CLI 探针逐项检查 | 规矩有工具盯着，才叫规矩 |

十二项偏差里，9 项已经修掉（类继承静默失效、大整数字面量在含浮点文件里被误读、`type(null)` 三端三个答案、单行 `if` 的跨行 `else` 被静默绑定、调试断点在函数体内失效、错误文案推荐不存在的 `num()`、`TypeError` 前缀重复、EOF 行号 9999 漏到用户面前、过期测试让门禁说谎）。

剩下 3 项仍然开着，白纸黑字写着没修：`LLONG_MIN` 字面量写不出来、浮点除零抛 `E1001` 与文档冲突、`until` 报错码不对。**没修就是没修，不写"基本可用"。**

#### U.2 第二条线：提速度

25,602 行的 `big.impor`（444,614 字节，165,606 个 token，正确输出 `4849446`）：

| 方案 | 耗时 | 倍数（相对原始） |
|---|---:|---:|
| 原始全后端 | 15.3 s | 1× |
| Python cfast 路线 | 2.2 s | 7× |
| **fastc 纯 C 前端** | **0.39 s** | **39×** |

`fastc` 的四条做法，没有一条是"写得更小心"，全是换前提：不做 AST、全部 `long long` 不装箱、输出缓冲按 2 倍增长（绕开平方项）、token 零拷贝指向源串。

正确性靠"老实退出"：子集外语法立刻打印 `文件:行号` 并退出码 3，上层回退标准后端。50 例对拍结果：正确 1、回退 49、输出不符 0、产物损坏 0。

解释器那边四轮做下来，L3 对 L0 是 **754.7 倍**（4.4 ms 对 3305.9 ms），红线是"功能一个字不改"，四套差分 88 例全部 0 差异。

同一天还验了两条**无效**的路，也写进文档了：常驻进程只省 0.45 秒（`python -c pass` 就 0.465 秒）；8 进程并行解析实测反而更慢，因为 93,402 个 AST 节点的序列化把收益吃光了。

#### U.3 第三条线：下到硬件

| 阶段 | 做成了什么 | 硬的证据 |
|---|---|---|
| S0 | `impor native build --elf` 产物在真 Linux 上跑对 | Debian 6.6.95 x86-64，5 例 stdout 逐字节正确、退出码正确、静态 ET_EXEC |
| S3 | `--freestanding` 裸机档 | `exit(42)` **5,024 字节**，能打印的 **5,200 字节**，门槛 ≥8192 判失败；门禁 16/16 |
| S4 | `std.os` 十四个内建 | 全部落在真实 syscall（open 2 / read 0 / write 1 / close 3 / stat 4 / lseek 8 / mmap 9 / munmap 11 + argc/argv/strlen）；门禁 21/21 |
| S5 | ELF64 加载器，**120 行 Impor 写的** | 不用 libc / ld.so / execve；按 `p_vaddr`/`p_flags` 铺段、收权限、手工摆初始栈、`jmp e_entry`；子程序退出码 7 原样传回；门禁 23/23 |
| 内核 | 4 KB 页粒度 + 每段权限 + CR0.WP | ring3 里真撞两次墙，两次 `err` 各归各位 |

S0 那个"最贵的一行"值得单独记一遍：`exit_group` 是 **231**，不是 233。

写错的表现是"输出全对、退出码 139"。静态检查查不出（233 是合法整数），字节级自检也查不出（ELF 结构完全正常），只有在一台真的 Linux 上跑，才能看见。

#### U.4 一张表：现在这些东西都能复验

| 想确认什么 | 命令 |
|---|---|
| 版本与基线（55 / 145 / 51 / 30） | `impor version` |
| 规范里那条结论是否还成立 | 照 §0.2 写一个探针 `impor run` 跑一遍 |
| 多后端是否还一致 | `python conformance\run_conformance.py` |
| 错误文案是否五项齐全 | `python tools/error_audit.py` |
| 快前端是否还老实 | `python tools/verify_fastc.py` |
| 性能是否还达标 | `python tools\bench_gate.py --check` |
| 能力矩阵是否还有"算错了"格 | `python tools\capability_gate.py --check` |
| 书里的代码是否还对 | `python book_check.py` |

八条命令，八个数。**这一版最值钱的东西不是那 39 倍，是这八条命令——因为它们让所有数字都变回了可以被推翻的东西。**

#### U.5 三句话，收在最后

1. **先立规矩再写功能。** 一个语言最贵的不是特性表，是"谁说了算"。
2. **量出来才算数。** 15.3 / 2.2 / 0.39，三个数摆在那儿；"理论上快 4 倍"的并行解析，实测不快，也照样写进文档。
3. **能生成不等于能跑对。** 0.39 秒编出来的东西，也可能一跑就 139。中间那道门，只能靠真机。

> 这三条，一条比一条不像编程，一条比一条更像做事。
