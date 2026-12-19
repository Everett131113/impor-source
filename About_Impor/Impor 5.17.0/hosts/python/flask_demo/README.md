# Flask 宿主嵌入演示

主程序是普通 Flask 应用，判定逻辑放在 `rules/grade.impor`。
**改规则只动 Impor 文件，`app.py` 一行不用改**——这就是"寄生嵌入"的最小形态。

## 跑

```
cd hosts\python\flask_demo
python app.py          # http://127.0.0.1:18300
```

依赖：Flask + 本仓库 `imporc_core/build/imp_embed.dll`（`pwsh -File imporc_core\build_embed.ps1` 构建）。
不需要 Impor CLI，不需要 gcc。

## 三条路由

| 请求 | 返回 |
|---|---|
| `GET /` | 演示页，两个按钮 |
| `POST /api/execute` `{"fn":"grade","args":["1999"]}` | `{"ok":true,"result":"P1"}` |
| `POST /api/execute` `{"fn":"boom"}` | `400` + `{"code":"E1001","kind":"ZeroDivisionError","line":15,"message":…,"why":…,"fix":…,"docs":…}` |

## 关键点

1. **错误是字段，不是栈**。`ImporError.as_dict()` 直接给出 `code / kind / line / message / why / fix / docs`，
   前端 `j.why` 就能渲染，不需要正则解析异常文本。
2. **执行预算**。`ImporVM(budget_ms=2000)`，超时 VM 被打断并返回 `-5 TIMEOUT`，宿主进程不受影响。
3. **单例与锁**。VM 是进程内单例且非线程安全，这里一把全局锁串行化；要真并发就一个线程一个进程。
4. **可回归**。`pwsh -File tools\embed_flask_smoke.ps1` 会起服务打真实 HTTP，断言 200/400 与字段齐全。

## 边界（别当成沙箱）

脚本仍能读文件、仍能 `ffi_call`。这里的"不可信"指**逻辑不可信**（会写死循环、会除零、会返回垃圾），
不是"恶意代码"。要防恶意，用子进程后端 + 独立账户。
