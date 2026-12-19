# -*- coding: utf-8 -*-
"""
Igame 启动垫片：被 launcher.impor / 游戏 bat 以独立进程拉起。

用法：
    python launch_game.py <games/<id>/game.impor>

职责：
  1. 以 Igame 库根目录为工作目录（保证游戏里的相对模块、相对资源都能解析）；
  2. 定位可用的 Impor.py 入口（环境变量 > D 盘 impor471 > 桌面镜像）；
  3. 用当前 Python 起一个独立子进程跑游戏，本垫片立即退出，大厅不被阻塞。
"""

import os
import sys
import subprocess

ROOT = os.path.dirname(os.path.abspath(__file__))

# Impor.py 候选位置（按优先级）
ENTRIES = [
    os.environ.get("IMPOR_ENTRY", ""),
    r"D:\ImporWork\impor471\Impor.py",
    r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor.py",
    r"C:\Users\41482\Desktop\Impor_Master_Files\ImporWorkAI\Impor 5.17.0\Impor.py",
    r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\_py_run5172\Impor.py",
]


def _pick_entry():
    for p in ENTRIES:
        if p and os.path.isfile(p):
            return p
    return None


def main():
    script = sys.argv[1] if len(sys.argv) > 1 else ""
    if not script:
        print("launch_game.py: 缺少游戏脚本路径", file=sys.stderr)
        return 1

    entry = _pick_entry()
    creationflags = 0x200 if os.name == "nt" else 0  # CREATE_NEW_PROCESS_GROUP，不阻塞大厅

    if entry is None:
        # 找不到 Impor.py：退回全局 impor 命令（与 launcher.impor 的兜底一致）
        subprocess.Popen(["impor", "run", script], cwd=ROOT,
                         creationflags=creationflags)
        return 0

    cmd = [sys.executable, "-X", "utf8", entry, "run", script]
    subprocess.Popen(cmd, cwd=ROOT, creationflags=creationflags)
    return 0


if __name__ == "__main__":
    sys.exit(main())
