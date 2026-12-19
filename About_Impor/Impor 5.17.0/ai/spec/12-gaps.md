## 10. 已知未覆盖（不要写进代码）

`async` / `await` / `final` 出现即报错（E2001）。**两个后端已知分叉，别踩**：①大于等于 1000 的浮点数打印不一致（C 产物 `1200.0`，解释器 `1.2e+003`），要比对文本先 `int()` 收整；②`def f(x=1)` 这种默认参数 C 后端当 1 用、解释器当 `None`，两边都别写。位运算 `& | ^ ~ <<` 不存在。列表推导、生成器表达式、解包赋值、装饰器、`try/except` 都没有——异常用 `try/catch/finally`。包管理器具在：`pkg init / add / install / lock / list / check / remove / search / upgrade / registry`（无公共索引，registry 可指向本地目录或 URL）；标准库靠 `import std.xxx`，49 个模块见 `docs/spec-5.17.md` 附录 C。
