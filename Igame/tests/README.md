# tests —— 探针 / 微基准 / 绘图核对

这里的脚本**不是引擎的一部分**，属于"改引擎前后手动跑一遍"的体检工具。全部在库根目录执行（模块搜索路径挂在库根）：

```
py -3.11 D:\ImporWork\impor471\Impor.py run tests\_probe_audio.impor
```

| 脚本 | 用途 |
| --- | --- |
| `_probe_audio.impor` | 单条音频轨能否开、放、停、释放 |
| `_probe_mix.impor` | BGM 循环轨 + 音效同时 playing（混音回归，旧单通道实现必 FAIL） |
| `_probe_mci.impor` | mciSendStringA 命令缓冲 / 返回码 |
| `_probe_gdi.impor` | GDI 对象计数（查泄漏） |
| `_probe_dpi_view.impor` | 125% / 150% 缩放下布局与裁切 |
| `_probe_measure.impor` | `igfx.measure` 与中文字宽 |
| `_probe_scene.impor` | `iscene` 状态机与转场 |
| `_bench_calls.impor` | 模块函数调用开销（解释 vs 编译路径） |
| `_bench_ffi*.impor` | FFI 调用开销（含原型缓存前后对比） |
| `_bench_builtin.impor` | `len` / `int` / `clock` 等内建开销 |
| `_bench_draw.impor` | 单次图元绘制耗时（rect / line / text / circle / vgrad / blit） |
| `_bench_frame.impor` | 模拟整帧拼装耗时 |
| `_bench_loop.impor` | 主循环空转 |
| `_bench_keys.impor` | 键盘批量读取 |
| `_bench_particle.impor` | 粒子池 update / draw |
| `_engine_drawtest.impor` | 图元覆盖测试（开窗看画面） |
| `_net_loopback.impor` / `_gnet_loopback.impor` | 联机层回环 |
| `_verify_draw.impor` | 截图核对 |

## 两条实测结论（改渲染前必读）

1. **解释执行上下文里的数字才算真实绘制成本。** 顶层/编译路径的紧凑循环里调 `ffi_call` 会贵到 3–6 ms/次，而同样调用在 `import` 进来的模块内约 100 µs。拿编译循环里的基准去估游戏帧预算，会得到一个乐观十几倍的结论。
2. **同一段绘制，放在游戏主循环里比放在隔离基准里贵 2–3 倍。** 所以优化要看"调用次数"，不只是看单次耗时：把 N 次图元合成 1 次 `blit` / `blit_key`，收益是叠乘的。

性能回归门禁不放这里，跟引擎自检在一起：`_engine_selftest.impor` 的「性能门禁」段（判定 + 缓动、粒子池 300 帧、键位导出 200 次，各自独立阈值）。