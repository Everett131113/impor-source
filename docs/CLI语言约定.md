# CLI 语言约定（say / say_en）

> 适用文件：`launcher/impor_cli.impor`。这是新增任何提示语前必须读的一页。

---

## 1　两种输出函数

| 函数 | 谁用 | 何时闭嘴 |
|---|---|---|
| `say(s)` | **中文**提示（给人看的过程信息） | `--quiet` 或 `IMPOR_LANG=en` |
| `say_en(s)` | **已经是英文**的结果行 | 只有 `--quiet` |
| `print(s)` | 不该用于 CLI 提示 | —— |

`say_en` 的名字容易误解：它不是"自动翻译"，只是"这行文案本身是英文，所以在英文模式下也要照常显示"。

---

## 2　为什么这么设计

老 CLI 的提示是 312 处直接 `print()`。把它们全部翻译成英文的成本远高于收益，而英文用户的真实痛点是**"输出里混着中文，脚本/CI 没法用"**，不是"每一句都要英文"。

所以策略是：**中文提示在英文模式下整体静默，只在关键节点输出英文结果行**。
用户看到的是干净的三行，而不是"英文标题 + 三十行中文"。

---

## 3　加新文案的规矩

1. 面向人的过程提示 → `say("…")`，中文。
2. 命令的结果行（成功/失败/路径/哈希）→ 两种语言各写一条，英文那条用 `say_en`：

```impor
if lang_is_en() == 1
    say_en("wrote    : " + out)
else
    say_en("已生成 " + out)
```

3. **不要**给 `say_en` 传中文句子——那会在英文模式里漏出中文。
4. `--quiet` 必须一路有效：`say` 与 `say_en` 都会检查 `gb_quiet`，自定义输出不要绕过它们。

---

## 4　子进程噪声：`gb_hide_child`

`imporc.exe` 自己会打中文（`已生成 …`、`imporc (Impor 自举编译器) v5.17`）。那不在 CLI 源码里，改不动。

英文模式下用 `gb_hide_child = 1` 给 imporc 的命令追加 `>nul 2>&1`，只压子进程、不压 CLI 自己的 `wrote` 行。
build 失败时会**再跑一次可见的命令**，把编译器原文放出来——错误细节比界面干净重要。

---

## 5　当前边界（别对外承诺超过这个）

- 已英文化：`--help-en` / `help en` / `IMPOR_LANG=en` 全局开关、`version`、`build`（含 `--sealed`、`--quiet`）、`check`（通过/失败）、未知子命令。
- 未英文化：`doctor`、`teach`、`pkg`、`lint`、`fmt`、`repl`、`editor` 等子命令的正文。这些在英文模式下**静默**（不是报错），需要用时走中文模式。
- 判据只认环境变量首字母（`e`/`E`），不做 locale 探测——避免引入新的平台依赖。

---

## 6　验收命令

```powershell
$env:IMPOR_LANG="en"
impor_native.exe version          # 单行英文
impor_native.exe build a.impor    # 只输出 wrote: / sealed: / sha256:
impor_native.exe check a.impor    # check ok :
impor_native.exe nosuch           # unknown command
$env:IMPOR_LANG=""                # 中文模式应与 5.17 完全一致
```
