# ImporOffice

用 Impor 写的一套文字处理软件。编译成**一个 HTML 文件**，双击就开，不联网、不装任何东西。

产物：`index.html`（约 118 KB，编译器 + 运行时 + 样式 + 逻辑全在里面）

---

## 打开

- 桌面快捷方式 **ImporOffice**
- 或者直接双击 `index.html`

第一次打开会自带一篇《ImporOffice · 能做什么》的说明文档，指针点进去就能改。

---

## 能做什么

| 能力 | 说明 |
|---|---|
| 七种段落样式 | 正文、标题一、标题二、标题三、引用、列表、代码 |
| 段内格式 | 加粗 B / 斜体 I / 下划线 U / 删除线 S，选中几个字就只改那几个字 |
| 字号与颜色 | 小 / 常 / 大 / 特大四档字号，红蓝绿灰四种字色，黄绿蓝三种高亮，「清」一键去掉行内格式 |
| 插图 | `Ctrl+V` 直接粘图，或点格式栏「图」选文件；自动缩到 1100 px 宽转 JPEG，A4 纸上撑满正文宽 |
| A4 纸张排版 | 794×1080 的真实纸张尺寸，打印出来就是 A4 |
| 左栏大纲 | 按标题自动生成，点一下就跳到那一段 |
| 多文档 | 同时开好几篇，随时切换 |
| 自动保存 | 存进浏览器本地（localStorage），关掉再开还在 |
| 撤销 | 最多 40 步，样式、增删段、移动、段内加粗都能撤 |
| 打印 / PDF | Ctrl+P 或点「打印 / PDF」，直接出 A4 |

### 快捷键

- `Ctrl + S` 保存
- `Ctrl + Z` 撤销
- `Ctrl + P` 打印 / 导出 PDF
- `Ctrl + B` 加粗 / `Ctrl + I` 斜体 / `Ctrl + U` 下划线
- `Ctrl + V` 粘贴截图或图片文件，插到当前段落后面

格式栏分两行：上行管整段样式，下行管段内排版（字重 → 字号 → 字色 → 高亮 → 清除）。带颜色的按钮都是点一下就作用在选区上，点完焦点不会从段落跑掉。
- `Enter` 在光标处分段（新段自动获得焦点）
- `Backspace` 在空段落上按，并回上一段
- `Shift + Enter` 段内换行

---

## 文件结构

```
apps/impor_office/
├── index.html        ← 构建产物，唯一需要的东西
├── state.impor       ← 文档模型 + 全部动作（新建/保存/撤销/样式/增删段…）
├── ui.impor          ← 组件（顶栏、格式栏、大纲、纸张、段落、状态栏）
├── pages.impor       ← 唯一的页面：整块工作台
├── app.impor         ← 入口：载入、挂载、全局命令
├── body.html         ← 外壳 CSS（约 200 行）+ 挂载点 + 键位桥
├── manifest.json     ← 打包清单
└── README.md
```

## 构建

在 Impor 5.17.0 根目录下：

```powershell
.\impor_native.exe run apps\impor_web\build\build_web.impor apps\impor_office apps\impor_office\index.html --ms 120000
```

输出：`build_web: 4 个源文件 → apps\impor_office\index.html（N 字符）`

## 跑起来靠什么

`apps/impor_web` 那套东西：

- `compiler/imporc.js` —— Impor → ES2020
- `rt/impor_rt.js` —— 值语义 + DOM diff + VIEW 层（`h/txt/each/cell/mount_app`）
- `template_app.html` —— 外壳，带错误面板和 `文件:行` 映射

也就是说：**这份文档编辑器的全部逻辑是 Impor 源码**，浏览器只会看到编译出来的 JS。

---

## 数据格式

`localStorage` key：`impor_office_v1`

```json
{
  "docs": [
    {
      "id": 1,
      "title": "未命名文档",
      "paras": [
        { "id": 1, "style": "h1", "text": "ImporOffice", "html": "", "src": "" },
        { "id": 2, "style": "p",  "text": "这是用 Impor 写的文档编辑器。", "html": "<b>这是用 Impor 写的</b>文档编辑器。", "src": "" },
        { "id": 3, "style": "img", "text": "", "html": "", "src": "data:image/jpeg;base64,/9j/4AA…" }
      ]
    }
  ],
  "cur": 0,
  "n": 18
}
```

- `style` 取值：`p` / `h1` / `h2` / `h3` / `quote` / `li` / `code` / `img`
- `img` 段落是一张独立成段的图，`src` 存压缩后的 dataURL；它的 `text` / `html` 恒为空，所以大纲和字数自动跳过
- `text` 是纯文字，给大纲、字数、阅读时长用
- `html` 是段内格式，空字符串表示这一段没有任何行内标签；回填时按 html 还原，所以加粗、字号、颜色都能活过重启
- 字号/字色/高亮都写成 `<span style="…">`（`font-size` / `color` / `background-color`），所以它们和 `Ctrl+B` 那种 `<b>` 可以叠在一起

---

## 已知边界

- **只有一个本地版**，没有服务端。文档存在浏览器里，清缓存就没了 —— 换机器要手动搬 JSON。
- **图片只能是独立段落**，不能左右环绕文字，也不能拖动改大小（一直撑满正文宽）。
- **单张图上限 900 KB**（base64 后），超了会直接拒绝并提示字节数；没做整份文档的体积预估。
- **不支持表格**。
- **没有行距、段落缩进、对齐方式**，也没有字体切换（正文固定宋体、标题固定雅黑）。
- **字号只有四档**，不是任意磅数；颜色只有 6 个预设色块，没有取色器。
- **localStorage 上限约 5 MB**，纯文字大约 200 万字；一张压缩后的图约 30–60 KB，所以塞二三十张图就到顶了，不适合堆图册。
- **撤销只记整份文档快照**，40 步封顶；撤销会重绘当前段落，光标位置会回到段首。
- 纸张固定 794×1080，窗口窄的时候要靠横向滚动（没做响应式缩排）。

## 下一步可以加

1. 行距 / 首行缩进 / 对齐
2. 图片宽度 50% / 75% / 100% 三档切换、图片说明文字
3. 导出 `.md` / `.docx`
4. 接 `netzero` 做云端同步（Impor 的零依赖后端已经跑通了）
5. 多窗口分屏 / 标签页