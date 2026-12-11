"""把 impor/c_runtime.c 同步进 impor/ctrans.py 的 _RUNTIME_C_EMBEDDED 内嵌副本。

内嵌副本只在 impor/c_runtime.c 缺失时使用（打包漏文件）。两份曾经漂移到
"内嵌副本编不过 cir.py 生成的代码"的程度，所以这里做成机械同步 + 测试守卫
（tests/test_runtime_embed.py）。

用法：
    py -3.11 tools/sync_embed_runtime.py        # 同步
    py -3.11 tools/sync_embed_runtime.py --check  # 只检查，漂移时退出码 1
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CTRANS = os.path.join(ROOT, "impor", "ctrans.py")
RUNTIME = os.path.join(ROOT, "impor", "c_runtime.c")
HEAD = '_RUNTIME_C_EMBEDDED = r"""'


def main(argv):
    check = "--check" in argv
    with open(CTRANS, "r", encoding="utf-8", newline="") as f:
        src = f.read()
    with open(RUNTIME, "r", encoding="utf-8") as f:
        rt = f.read()
    if HEAD not in src:
        sys.stderr.write("ctrans.py 里找不到内嵌副本标记 %s\n" % HEAD)
        return 2
    i = src.index(HEAD) + len(HEAD)
    j = src.index('\n"""', i)
    old = src[i + 1:j]
    same = old.strip() == rt.strip()
    if check:
        if not same:
            sys.stderr.write("内嵌运行时副本已漂移：跑 py -3.11 tools/sync_embed_runtime.py\n")
            return 1
        print("内嵌副本与 impor/c_runtime.c 一致（%d 字节）" % len(rt))
        return 0
    if same:
        print("已是最新，无需同步")
        return 0
    new = "\n" + rt.rstrip("\n")
    out = src[:i + 1] + new + src[j:]
    with open(CTRANS, "w", encoding="utf-8", newline="") as f:
        f.write(out)
    print("已同步：%d 字节 → %d 字节" % (len(old), len(new)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))