## 10. 已知未覆盖（不要写进代码）

`async` / `await` / `final` 出现即报错（E2001）。位运算 `& | ^ ~ <<` 不存在。列表推导、生成器表达式、解包赋值、装饰器、`try/except` 都没有——异常用 `try/catch/finally`。包管理器具在：`pkg init / add / install / lock / list / check / remove / search / upgrade / registry`（无公共索引，registry 可指向本地目录或 URL）；标准库靠 `import std.xxx`，49 个模块见 `docs/spec-5.17.md` 附录 C。
