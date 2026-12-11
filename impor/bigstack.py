# -*- coding: utf-8 -*-
"""在「大栈线程」里执行函数，给解释器留够 C 栈。

背景（5.17.4）：解释器主线程默认栈 1 MB。为了支持 3200 层 Impor 递归，
`Interpreter.__init__` 把 Python 帧上限放到 `max_depth * 70`（≈22 万帧）；
但 CPython 3.11 的帧分配在 C 栈上，22 万帧远超 1 MB，结果是**进程被栈溢出
直接杀掉**——`impor run` 里看不到任何输出，只有 rc=1。

原来只有 `--max-depth 500` 这种小深度才走得到「递归过深 [E1011]」的正规诊断。
把执行体放进 64 MB 栈的线程后，3200 层的断言先于 C 栈触发，诊断恢复。
"""
import threading

# 64 MB：3200 层 × 约 7 帧 × 每帧几千字节，留足余量。
STACK_BYTES = 64 * 1024 * 1024


def call_with_big_stack(fn, stack_bytes=STACK_BYTES):
    """在指定栈大小的线程里执行 fn()，返回值原样带回，异常原样抛回。

    BaseException（含 SystemExit）也一并转交，语义与直接调用一致。
    """
    box = {}

    def _target():
        try:
            box["value"] = fn()
        except BaseException as e:  # noqa: BLE001 —— 原样转交，不吞
            box["error"] = e

    old = threading.stack_size()
    applied = False
    try:
        threading.stack_size(stack_bytes)
        applied = True
    except (ValueError, RuntimeError):
        applied = False
    try:
        t = threading.Thread(target=_target, name="impor-bigstack")
        t.start()
        t.join()
    finally:
        if applied:
            try:
                threading.stack_size(old)
            except (ValueError, RuntimeError):
                pass

    if "error" in box:
        raise box["error"]
    return box.get("value")