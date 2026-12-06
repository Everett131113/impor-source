# -*- coding: utf-8 -*-
"""Impor 常驻执行器（5.17.3）。

问题：编辑器点「运行」，旧路径是起一个新进程跑 `python -m impor run FILE`。
这个进程每次都要重新付「解释器启动 + import impor.cli」，实测 620~810 ms；
如果脚本走原生后端，还要再付一次产物启动（本机杀软扫新 exe，实测 1.5~5.5 s，
时快时慢）。同一个脚本连点两次运行，用户体验是「按了没反应」。

做法：常驻一个进程，把 `import impor.cli` 这一步做掉并保持热态，脚本直接在它
里面执行；再加一层「源码哈希 → AST」的增量编译缓存，改完保存再运行只重算改动
过的那个文件。

代价与边界（老实写在这里）：
- 脚本在主线程之外的同一进程里跑，所以它看到的模块缓存、环境变量、cwd 是共享的。
  每个脚本仍然是新的 Interpreter 实例，全局变量不串。
- 一个执行器同一时间只服务一个脚本；并发时第二个请求拿到 busy，由编辑器回落到
  原来的子进程路径。
- 「停止」无法像进程那样硬杀线程，编辑器会直接杀掉执行器进程；下次运行自动重启。

用法：
    python launcher\\impor_runner.py --serve      # 常驻
    python launcher\\impor_runner.py --status     # 在不在
    python launcher\\impor_runner.py --stop       # 退出
    python launcher\\impor_runner.py FILE [...]   # 没有常驻时命令行直接跑（调试用）
"""
import hashlib
import json
import os
import socket
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

PORT_FILE = os.path.join(os.environ.get("TEMP") or ".", "impor-runner.port")
TRACE_FILE = os.path.join(os.environ.get("TEMP") or ".", "impor-runner-trace.txt")
DEFAULT_PORT = 47616
IDLE_EXIT = 2 * 3600
END_MARK = "\x00IMPOR-RUN-END "
_CACHE_LIMIT = 64


def _trace(msg):
    try:
        with open(TRACE_FILE, "a", encoding="utf-8") as fh:
            fh.write("%s  %s\n" % (time.strftime("%H:%M:%S"), msg))
    except Exception:
        pass


def _read_port():
    try:
        with open(PORT_FILE, "r", encoding="utf-8") as fh:
            return int(fh.read().strip())
    except Exception:
        return None


def _connect(timeout=0.4):
    port = _read_port()
    if not port:
        return None
    try:
        return socket.create_connection(("127.0.0.1", port), timeout=timeout)
    except Exception:
        return None


def _send(payload, timeout=2.0):
    s = _connect()
    if s is None:
        return None
    try:
        s.settimeout(timeout)
        s.sendall((json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8"))
        return s.recv(4096).decode("utf-8", "replace").strip()
    except Exception:
        return None
    finally:
        try:
            s.close()
        except Exception:
            pass


# ---------------- 增量编译缓存 ----------------

_ast_cache = {}
_ast_lock = threading.Lock()
_ast_stats = {"hit": 0, "miss": 0}


def _install_ast_cache():
    """给 impor.cli 的 parse_source 套一层「源码哈希 → AST」缓存。

    parse_source 是纯函数（同一份源码 + 文件名 → 同一棵树），用内容哈希做键，
    不存在过期问题：改一个字就换键。命中省下的是一次词法 + 语法分析。
    """
    try:
        from impor import cli as _cli
    except Exception as exc:
        _trace("安装 AST 缓存失败：%s" % (exc,))
        return False
    if getattr(_cli, "_impor_ast_cached", False):
        return True
    orig = _cli.parse_source

    def cached(body, *args, **kwargs):
        filename = kwargs.get("filename")
        if filename is None and args:
            filename = args[0]
        key = hashlib.sha1((filename or "") .encode("utf-8", "replace")).hexdigest()[:8] + \
            ":" + hashlib.sha1(body.encode("utf-8", "replace")).hexdigest()
        with _ast_lock:
            hit = _ast_cache.get(key)
            if hit is not None:
                _ast_stats["hit"] += 1
                return hit
        tree = orig(body, *args, **kwargs)
        with _ast_lock:
            if len(_ast_cache) >= _CACHE_LIMIT:
                _ast_cache.clear()
            _ast_cache[key] = tree
            _ast_stats["miss"] += 1
        return tree

    _cli.parse_source = cached
    _cli._impor_ast_cached = True
    return True


def cache_stats():
    with _ast_lock:
        return dict(_ast_stats), len(_ast_cache)


# ---------------- 执行 ----------------

class _Job(object):
    def __init__(self, conn):
        self.conn = conn
        self.aborted = False
        self.lock = threading.Lock()

    def write(self, text):
        if text:
            try:
                self.conn.sendall(text.encode("utf-8", "replace"))
            except Exception:
                self.aborted = True

    def end(self, rc):
        try:
            self.conn.sendall(("%s%d\n" % (END_MARK, rc)).encode("utf-8"))
        except Exception:
            pass


class _Stream(object):
    """把脚本的 print 直接变成 socket 上的字节流（按行攒，行内不切碎）。

    5.17.8：原来一行一次 sendall，一个打印 200 行的脚本就是 200 次系统调用
    （本机实测占「运行首行」十几毫秒）。现在按「32 行 / 8KB / 12ms 任意一条到」
    合并发送：首行照样立刻出（12ms 兜底），大量输出时系统调用少两个数量级。
    """

    FLUSH_LINES = 32
    FLUSH_BYTES = 8192
    FLUSH_MS = 12.0

    def __init__(self, job):
        self.job = job
        self.buf = ""
        self.out = []
        self.nbytes = 0
        self.lines = 0
        self.last = time.perf_counter()
        self.encoding = "utf-8"

    def _flush(self):
        if self.out:
            self.job.write("".join(self.out))
            self.out = []
            self.nbytes = 0
            self.lines = 0
        self.last = time.perf_counter()

    def write(self, text):
        if not text:
            return
        self.buf += text
        if "\n" not in self.buf:
            if (time.perf_counter() - self.last) * 1000.0 >= self.FLUSH_MS:
                self._flush()
            return
        head, self.buf = self.buf.rsplit("\n", 1)
        self.out.append(head + "\n")
        self.lines += head.count("\n") + 1
        self.nbytes += len(head) + 1
        if (self.lines >= self.FLUSH_LINES or self.nbytes >= self.FLUSH_BYTES
                or (time.perf_counter() - self.last) * 1000.0 >= self.FLUSH_MS):
            self._flush()

    def flush(self):
        if self.buf:
            self.out.append(self.buf)
            self.buf = ""
            self.nbytes += len(self.out[-1])
        self._flush()

    def isatty(self):
        return False


def _exec_request(job, msg):
    path = msg.get("path") or ""
    if not path or not os.path.isfile(path):
        job.write("找不到文件：%s\n" % path)
        job.end(2)
        return
    try:
        from impor import cli
    except Exception as exc:
        job.write("执行器加载 impor.cli 失败：%s\n" % (exc,))
        job.end(2)
        return

    args = [str(a) for a in (msg.get("args") or [])]
    # 编辑器默认走解释器：原生后端要编译（gcc 1.3~5.5 s）且受杀软扫新 exe 影响，
    # 实测同一个 hello 脚本直接跑产物 67 ms 与 4.1 s 交替出现，不适合「点一下就出结果」。
    native = bool(msg.get("native"))
    old_native = os.environ.get("IMPOR_RUN_NATIVE")
    os.environ["IMPOR_RUN_NATIVE"] = "1" if native else "0"
    old_cwd = os.getcwd()
    cwd = msg.get("cwd") or os.path.dirname(os.path.abspath(path)) or old_cwd
    out = _Stream(job)
    old_stdout, old_stderr = sys.stdout, sys.stderr
    t0 = time.perf_counter()
    rc = 0
    try:
        try:
            os.chdir(cwd)
        except Exception:
            pass
        sys.stdout = out
        sys.stderr = out
        rc = cli.main(["run", path] + args) or 0
    except SystemExit as exc:
        rc = int(getattr(exc, "code", 0) or 0)
    except Exception as exc:
        job.write("执行器内部错误：%s: %s\n" % (type(exc).__name__, exc))
        rc = 3
    finally:
        try:
            out.flush()
        except Exception:
            pass
        sys.stdout, sys.stderr = old_stdout, old_stderr
        try:
            os.chdir(old_cwd)
        except Exception:
            pass
        if old_native is None:
            os.environ.pop("IMPOR_RUN_NATIVE", None)
        else:
            os.environ["IMPOR_RUN_NATIVE"] = old_native
    dt = (time.perf_counter() - t0) * 1000
    _trace("run %s rc=%d %.0fms" % (os.path.basename(path), rc, dt))
    job.write("")   # 无操作，保持顺序
    job.end(rc)


def serve():
    t0 = time.perf_counter()
    try:
        import impor.cli  # noqa: F401
    except Exception as exc:
        _trace("预热失败：%s" % (exc,))
        return 1
    _install_ast_cache()
    _trace("预热完成 %.0fms（impor.cli + AST 缓存）" % ((time.perf_counter() - t0) * 1000))

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    port = DEFAULT_PORT
    for _ in range(8):
        try:
            srv.bind(("127.0.0.1", port))
            break
        except OSError:
            port += 1
    else:
        _trace("端口全占用，执行器退出")
        return 1
    srv.listen(8)
    try:
        with open(PORT_FILE, "w", encoding="utf-8") as fh:
            fh.write(str(port))
    except Exception:
        pass
    _trace("执行器就绪，端口 %d，PID %d" % (port, os.getpid()))
    print("Impor 执行器已启动（端口 %d）。Ctrl+C 退出。" % port)

    busy = threading.Lock()
    last_active = time.time()
    try:
        while True:
            if time.time() - last_active > IDLE_EXIT:
                _trace("空闲超时，执行器退出")
                break
            srv.settimeout(30.0)
            try:
                conn, _addr = srv.accept()
            except socket.timeout:
                continue
            try:
                conn.settimeout(5.0)
                raw = conn.recv(65536).decode("utf-8", "replace")
            except Exception:
                conn.close()
                continue
            try:
                msg = json.loads(raw.strip() or "{}")
            except Exception:
                msg = {}
            cmd = msg.get("cmd") or ""
            if cmd == "ping":
                try:
                    conn.sendall(json.dumps({"ok": True, "pid": os.getpid(),
                                             "cache": cache_stats()[1]}).encode("utf-8") + b"\n")
                except Exception:
                    pass
                conn.close()
                last_active = time.time()
                continue
            if cmd == "quit":
                try:
                    conn.sendall(b"bye\n")
                except Exception:
                    pass
                conn.close()
                _trace("收到退出指令")
                break
            if cmd == "run":
                if not busy.acquire(False):
                    try:
                        conn.sendall(("%s%d\n" % (END_MARK, 7)).encode("utf-8"))
                    except Exception:
                        pass
                    conn.close()
                    continue
                last_active = time.time()
                job = _Job(conn)

                def work(job=job, msg=msg):
                    try:
                        conn.settimeout(None)
                        _exec_request(job, msg)
                    finally:
                        try:
                            conn.close()
                        except Exception:
                            pass
                        busy.release()
                        _trace("执行结束")
                threading.Thread(target=work, daemon=True).start()
                last_active = time.time()
                continue
            try:
                conn.sendall(b"?\n")
            except Exception:
                pass
            conn.close()
    finally:
        try:
            srv.close()
        except Exception:
            pass
        try:
            os.remove(PORT_FILE)
        except Exception:
            pass
    return 0


def status():
    s = _connect()
    if s is None:
        print("没有常驻执行器")
        return 2
    try:
        s.sendall(b'{"cmd":"ping"}\n')
        print("执行器在线：%s" % s.recv(4096).decode("utf-8", "replace").strip())
        return 0
    finally:
        s.close()


def stop():
    reply = _send({"cmd": "quit"})
    print("已通知执行器退出：%s" % (reply or "无响应"))
    return 0 if reply else 2


def main(argv):
    flags = set(a for a in argv[1:] if a.startswith("--"))
    args = [a for a in argv[1:] if not a.startswith("--")]
    if "--stop" in flags:
        return stop()
    if "--status" in flags:
        return status()
    if "--serve" in flags:
        return serve()
    if args:
        if _send({"cmd": "run", "path": os.path.abspath(args[0]),
                  "args": args[1:]}) is None:
            print("没有常驻执行器，直接在本进程跑（会慢一些）")
        return 0
    return status()


if __name__ == "__main__":
    sys.exit(main(sys.argv) or 0)