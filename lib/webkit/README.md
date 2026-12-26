# webkit 1.0.0

Web 前端小工具包，0 依赖，只用 Impor 内建（`ord` / `chr` / `strreplace` / `strfind` / `len` / `to_str`）。
断言：`webkit_test.impor`，32 条全绿。

## 装法

包已在 `lib/webkit/`，`impor pkg list` 可看到。**也已发布到官方源**（`dist\registry\webkit\webkit-1.0.0.zip`，索引 16 行之一），别的工程可以直接装：

```powershell
impor pkg registry <SDK>\dist\registry
impor pkg install webkit          # 按 impor.toml 约束挑版本，核对 sha256
```

库代码只用 `print`、不用 `say`——`say` 只在 native64 后端存在，`build` / `run` 走 C（tcc）后端会报 `E1099`。

脚本里直接：

```impor
import webkit as wk
print(wk.html_escape("<b>"))          // &lt;b&gt;
print(wk.mime_of("app.js"))           // application/javascript; charset=utf-8
print(wk.status_text(404))            // Not Found
var q = wk.query_parse("q=%E4%B8%AD%E6%96%87&n=42")
print(q["q"])                         // 中文
```

## API

| 函数 | 说明 |
| --- | --- |
| `html_escape(s)` | 转义 `& < > " '` 五个字符；先转 `&`，不会二次转义 |
| `attr_escape(s)` | 用于属性值，额外挡反引号、换行、制表符 |
| `url_decode(s)` | `%XX` 解码，支持 UTF-8 多字节（`%E4%B8%AD` → 中）；`+` → 空格；孤立 `%` 原样保留 |
| `query_parse(qs)` | `a=1&b=x+y` → dict；无值键保留空串；重复键后者胜 |
| `mime_of(name)` | 按扩展名给 MIME，覆盖 html/css/js/mjs/json/wasm/png/jpg/svg/ico/woff2/impor 等，未知回落 `application/octet-stream` |
| `status_text(code)` | 200/204/301/302/304/400/404/405/500 的短语，其它返回 `Unknown` |

## 两个必须知道的坑

1. **本包文件内部不写行注释。** Impor 5.17.0 native 后端存在「模块含内部行注释 → 导出函数前缀错乱」的缺陷，`import` 后调用会报 `E1008 名字未定义：imx_<模块>_<函数>`。删掉注释即恢复。详见 `docs/模块注释触发的导出前缀错乱-5.17.0.md`。所以函数之间是纯代码，说明集中在文件末尾和这里。
2. **没有 `substr` 内建。** 取子串用切片 `s[a:b]`（native 后端实测可用），不要逐字符拼字符串。
