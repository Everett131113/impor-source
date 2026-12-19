# -*- coding: utf-8 -*-
"""Impor 常驻预热进程（5.17.3）。

问题：冷启动要 1s 左右，其中「Python 解释器 + tkinter + 建 Tk 根 + import impor.editor」
占了 800ms 以上，而且每次开窗都重付一遍。

做法：常驻一个进程，把上面这些都做完并保持热态，只在托盘/后台等着。
用户点图标时，客户端把「打开这些文件」的请求发过去，热进程直接建界面——
只剩「建 Tk 根 + 建界面」两段，实测从 1s 降到 0.3s 以内。

用法：
    python launcher\\impor_resident.py --serve         # 常驻（可加到开机启动）
    python launcher\\impor_resident.py --probe         # 探测：有常驻就打开，没有就退出 2
    python launcher\\impor_resident.py --status        # 看常驻在不在、热了多久
    python launcher\\impor_resident.py --stop          # 让常驻退出

客户端约定：返回 0 表示「已经交给常驻进程，请别自己再启动」，
返回 2 表示「没有常驻」，调用方按老路径启动即可。

设计约束：
- 不用多进程/多线程跑 GUI：Tk 必须在主线程，所以主线程就是「等请求 → 跑主循环 → 回来接着等」。
- 一次只服务一个窗口；窗口关掉后重新等请求，模块缓存依然热着。
- 闲太久（默认 4 小时）自动退出，不留垃圾进程。
"""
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

PORT_FILE = os.path.join(os.environ.get("TEMP") or ".", "impor-resident.port")
TRACE_FILE = os.path.join(os.environ.get("TEMP") or ".", "impor-resident-trace.txt")
DEFAULT_PORT = 47615
IDLE_EXIT = 4 * 3600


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


def _connect(timeout=0.6):
    port = _read_port()
    if not port:
        return None
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        return s
    except Exception:
        return None


def _send(payload, timeout=2.0):
    s = _connect()
    if s is None:
        return None
    try:
        s.settimeout(timeout)
        s.sendall((json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8"))
        try:
            data = s.recv(4096)
        except socket.timeout:
            data = b""
        return data.decode("utf-8", "replace").strip()
    except Exception:
        return None


# ---------------- 客户端 ----------------

def client(files, wait=0.0):
    reply = _send({"cmd": "open", "files": list(files)})
    if not reply:
        return 2
    if reply.startswith("ok"):
        if wait:
            # --probe 用：等常驻把界面建完，量出真实耗时
            time.sleep(wait)
        return 0
    return 2


def status():
    reply = _send({"cmd": "status"})
    if not reply:
        print("没有常驻进程")
        return 2
    print("常驻在线：%s" % reply)
    return 0


def stop():
    reply = _send({"cmd": "quit"})
    print("已通知常驻退出：%s" % (reply or "无响应"))
    return 0 if reply else 2


# ---------------- 服务端 ----------------

def _warm():
    """把冷启动里最贵的几段先做完并留在模块缓存里。"""
    t0 = time.perf_counter()
    import tkinter  # noqa: F401
    t1 = time.perf_counter()
    from impor import editor  # noqa: F401
    t2 = time.perf_counter()
    _trace("预热完成：tkinter %.0fms，impor.editor %.0fms" % ((t1 - t0) * 1000, (t2 - t1) * 1000))
    return editor


def _run_editor(files):
    """在已热进程里建界面并跑主循环；窗口关掉后返回。"""
    import tkinter as tk
    from impor import editor

    t0 = time.perf_counter()
    ready = {"t": None}
    base_init = editor.App.__init__

    def patched(self, root, _base=base_init, _files=tuple(files)):
        _base(self, root)
        ready["t"] = time.perf_counter()
        _trace("界面就绪 %.0fms" % ((ready["t"] - t0) * 1000))
        if _files:
            def open_all():
                for p in _files:
                    try:
                        self.open_path(p)
                    except Exception:
                        pass
            try:
                root.after(150, open_all)
            except Exception:
                pass

    editor.App.__init__ = patched
    try:
        # 已经热了，不需要启动窗兜底：直接建根窗口交给 editor.main，
        # 省掉外壳那段「先画启动窗再交班」（约 0.5~0.6s）。
        try:
            editor.enable_dpi_awareness()
        except Exception:
            pass
        root = tk.Tk()
        try:
            editor.enable_dwm(root)
        except Exception:
            pass
        editor.main(root=root)
    except Exception as exc:
        _trace("常驻启动失败：%s" % (exc,))
        try:
            import impor_shell
            impor_shell.main(list(files))
        except Exception:
            pass
    finally:
        editor.App.__init__ = base_init
    dt = (time.perf_counter() - t0) * 1000
    _trace("窗口生命周期 %.0fms（界面就绪 %.0fms）" % (
        dt, ((ready["t"] - t0) * 1000) if ready["t"] else -1))


def serve():
    editor = _warm()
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
        _trace("端口全被占用，常驻退出")
        return 1
    srv.listen(4)
    try:
        with open(PORT_FILE, "w", encoding="utf-8") as fh:
            fh.write(str(port))
    except Exception:
        pass
    _trace("常驻已就绪，端口 %d，PID %d" % (port, os.getpid()))
    print("Impor 常驻已启动（端口 %d）。Ctrl+C 退出。" % port)

    last_active = time.time()
    try:
        while True:
            if time.time() - last_active > IDLE_EXIT:
                _trace("空闲超时，常驻退出")
                break
            srv.settimeout(30.0)
            try:
                conn, _addr = srv.accept()
            except socket.timeout:
                continue
            with conn:
                try:
                    raw = conn.recv(65536).decode("utf-8", "replace")
                except Exception:
                    continue
                try:
                    msg = json.loads(raw.strip() or "{}")
                except Exception:
                    msg = {}
                cmd = msg.get("cmd") or ""
                if cmd == "status":
                    conn.sendall(("在线 pid=%d 热了 %.0f 分钟\n" % (
                        os.getpid(), (time.time() - (last_active - 0)) / 60)).encode("utf-8"))
                    continue
                if cmd == "quit":
                    conn.sendall(b"bye\n")
                    _trace("收到退出指令")
                    break
                if cmd == "open":
                    conn.sendall(b"ok\n")   # 先回执，客户端立刻退出
                    files = [f for f in (msg.get("files") or []) if isinstance(f, str)]
                    last_active = time.time()
                    _trace("收到打开请求：%d 个文件" % len(files))
                    try:
                        _run_editor(files)
                    except Exception as exc:
                        _trace("打开失败：%s" % (exc,))
                    last_active = time.time()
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


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    flags = set(a for a in argv[1:] if a.startswith("--"))
    if "--stop" in flags:
        return stop()
    if "--status" in flags:
        return status()
    if "--serve" in flags:
        return serve()
    if "--probe" in flags:
        return client(args)
    return client(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv) or 0)