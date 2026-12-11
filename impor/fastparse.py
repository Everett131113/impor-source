"""并行解析加速器：把大文件按顶层语句边界切块，多进程同时建 AST。

限制与取舍：
  - 只处理"顶层语句可以独立成块"的源码。`elif/else/except/finally` 视作上一块的
    续行，缩进行自然归入上一块；含跨行括号表达式的极端写法会切错，此时整体回退
    到单进程解析（结果正确，只是不快）。
  - Windows 下多进程是 spawn 语义，每个 worker 都要重新 import 整个 impor（约
    0.6s）。所以进程池必须复用，不能每次编译新建——冷启动的进程池反而是负优化。
"""
import os
import pickle
import time

_CONT = ("elif", "else", "elseif", "except", "finally")

# 每个 worker 进程里的解析函数（必须是模块级，spawn 才能按名导入）
def _parse_chunk(job):
    text, name = job
    from . import interpreter
    t0 = time.perf_counter()
    ast = interpreter.parse_source(text, name)
    return pickle.dumps(ast), time.perf_counter() - t0


def split_top_level(body):
    """按顶层语句切块。返回 [(text, lineno), ...]。切不准时返回 None。"""
    lines = body.splitlines(True)
    chunks = []
    cur = []
    cur_start = 1
    depth = 0          # 括号深度，跨行表达式时 != 0
    for i, line in enumerate(lines, 1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            cur.append(line)
            continue
        indent = len(line) - len(line.lstrip())
        head = stripped.split(None, 1)[0] if stripped else ""
        head = head.rstrip(":(,")
        starts_new = (indent == 0 and depth == 0 and head not in _CONT
                      and not stripped[0] in ")]}.,+-*/%&|^=<>"
                      and not stripped.startswith("\\"))
        if starts_new and cur:
            chunks.append(("".join(cur), cur_start))
            cur = []
            cur_start = i
        cur.append(line)
        depth += line.count("(") + line.count("[") + line.count("{")
        depth -= line.count(")") + line.count("]") + line.count("}")
        if depth < 0:
            return None
    if cur:
        chunks.append(("".join(cur), cur_start))
    if depth != 0:
        return None
    return chunks


def _merge(blobs, chunks):
    from .interpreter import Block
    stmts = []
    for blob, (_, ln) in zip(blobs, chunks):
        sub = pickle.loads(blob)
        stmts.extend(getattr(sub, "stmts", []) or [])
    return Block(stmts, 0, 0)


def _bundle(chunks, want):
    """把碎片块合并成约 want 个任务包，减少跨进程往返次数。"""
    if len(chunks) <= want:
        return chunks
    per = (len(chunks) + want - 1) // want
    out = []
    for i in range(0, len(chunks), per):
        group = chunks[i:i + per]
        out.append(("".join(t for t, _ in group), group[0][1]))
    return out


def parse_parallel(body, filename="<big>", pool=None, min_lines=4000, workers=None,
                   bundles=32):
    """并行解析。返回 (ast, 说明)。pool 为 None 时用单进程（仅切块不改语义）。"""
    nlines = body.count("\n") + 1
    if nlines < min_lines or pool is None:
        from .interpreter import parse_source
        return parse_source(body, filename), "single"

    chunks = split_top_level(body)
    if not chunks or len(chunks) < 8:
        from .interpreter import parse_source
        return parse_source(body, filename), "single(unsplittable)"
    chunks = _bundle(chunks, bundles)

    jobs = [(text, "%s:%d" % (filename, ln)) for text, ln in chunks]
    try:
        blobs = list(pool.map(_parse_chunk, jobs))
    except Exception as exc:                     # pickle 失败 / 子进程异常
        from .interpreter import parse_source
        return parse_source(body, filename), "single(fallback: %s)" % type(exc).__name__
    try:
        ast = _merge([b[0] for b in blobs], chunks)
    except Exception as exc:
        from .interpreter import parse_source
        return parse_source(body, filename), "single(merge-fallback: %s)" % type(exc).__name__
    return ast, "parallel/%d" % len(chunks)


def make_pool(workers=None, warm=True):
    """建一个复用的进程池。warm=True 时立刻派发一个空任务把 worker 唤醒。"""
    from concurrent.futures import ProcessPoolExecutor
    import multiprocessing as mp
    workers = workers or max(2, min(16, (os.cpu_count() or 4)))
    pool = ProcessPoolExecutor(max_workers=workers, mp_context=mp.get_context("spawn"))
    if warm:
        try:
            list(pool.map(_parse_chunk, [("x = 1\n", "warm")] * workers))
        except Exception:
            pass
    return pool