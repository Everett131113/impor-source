"""生成 imporworkai.impor 里的「子模块顶层函数转发」块。

背景（缺陷清单 #11）：`import imporworkai as ai` 之后，只有手写包装的那几十个名字
能写成 `ai.xxx`，其余得写成 `ai.core.xxx` / `ai.nn.xxx`。子模块并没有 `export`
语句（导入即拿到全部顶层名字），所以顶层不会自动带上它们。

做法：扫描 lib/iwa_*.impor 里的顶层 def（跳过内部实现：bw_* / 下划线开头 /
少量图上内部函数），为尚未包装的名字生成一行转发 def + 一条 export。
生成的块夹在 BEGIN/END 标记之间，重复运行是幂等的（整块重写）。

用法（项目根目录）：
    python tools/gen_ai_ns.py            # 重写块
    python tools/gen_ai_ns.py --check    # 只检查是否最新，过期退出码 1
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIB = ROOT / "lib"
MAIN = LIB / "imporworkai.impor"

BEGIN = "// ===== BEGIN auto-ns: 由 tools/gen_ai_ns.py 生成，勿手改 ====="
END = "// ===== END auto-ns ====="

# 模块顺序即优先级：同名函数由靠前的模块接管
MODULES = [
    ("iwa_core", "core"),
    ("iwa_nn", "nn"),
    ("iwa_optim", "optim"),
    ("iwa_data", "data"),
    ("iwa_metrics", "metrics"),
    ("iwa_io", "io"),
    ("iwa_math", "mathx"),
    ("iwa_layer", "layer"),
    ("iwa_loss", "lfn"),
    ("iwa_train", "train"),
    ("iwa_export", "ex"),
    ("iwa_conv", "cv"),
    ("iwa_rnn", "rnnx"),
    ("iwa_util", "util"),
]

# 内部实现不往顶层转发
SKIP = {
    "wrap_out", "run_backward", "dispatch_node", "randn1",
    "slice_rows", "slice_labels", "make_batches", "batch_loss",
}


def _match_paren(text, start):
    """text[start] == '('，返回配对右括号的下标。"""
    depth = 0
    i = start
    while i < len(text):
        ch = text[i]
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
            if depth == 0:
                return i
        elif ch == '"':
            i += 1
            while i < len(text) and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        i += 1
    return -1


def parse_defs(path):
    """返回 [(name, params_text)]，只取列 0 的顶层 def。"""
    text = path.read_text(encoding="utf-8")
    out = []
    for m in re.finditer(r"(?m)^def ([A-Za-z_]\w*)\(", text):
        name = m.group(1)
        lp = m.end() - 1
        rp = _match_paren(text, lp)
        if rp < 0:
            continue
        out.append((name, text[lp + 1:rp].strip()))
    return out


def parse_classes(path):
    text = path.read_text(encoding="utf-8")
    return {m.group(1) for m in re.finditer(r"(?m)^class ([A-Za-z_]\w*)", text)}


def split_params(params_text):
    """按顶层逗号切参数（默认值里可能有括号/列表）。"""
    if not params_text.strip():
        return []
    parts, depth, cur = [], 0, ""
    for ch in params_text:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        parts.append(cur.strip())
    return parts


def build_block():
    main_text = MAIN.read_text(encoding="utf-8")
    # 先剥掉上一版 auto-ns 块，否则第二次生成会把块里的转发名当成"已有"，结果清空
    if BEGIN in main_text and END in main_text:
        head, tail = main_text.split(BEGIN, 1)[0], main_text.split(END, 1)[1]
        main_text = head + tail
    have = set(re.findall(r"(?m)^def ([A-Za-z_]\w*)", main_text))
    have |= parse_classes(MAIN)

    lines = [BEGIN,
             "// 这些包装让 `ai.名字` 与 `ai.子模块.名字` 等价；改子模块后重跑生成器。"]
    exports = []
    for mod, alias in MODULES:
        path = LIB / (mod + ".impor")
        if not path.exists():
            continue
        for name, params_text in parse_defs(path):
            if name in have or name in SKIP or name.startswith("_"):
                continue
            plist = split_params(params_text)
            names = []
            ok = True
            for p in plist:
                pname = p.split("=")[0].strip()
                if not re.fullmatch(r"[A-Za-z_]\w*", pname):
                    ok = False      # 变参等罕见写法：跳过，保留 ai.子模块.name
                    break
                names.append(p)
            if not ok:
                continue
            have.add(name)
            exports.append(name)
            lines.append("def %s(%s)" % (name, ", ".join(names)))
            lines.append("    return %s.%s(%s)" % (
                alias, name, ", ".join(n.split("=")[0].strip() for n in names)))
    lines.append("")
    lines.append("// 转发名的 export（与上面一一对应）")
    for i in range(0, len(exports), 8):
        lines.append("export " + " ".join(exports[i:i + 8]))
    lines.append(END)
    return "\n".join(lines), len(exports)


def main():
    block, count = build_block()
    text = MAIN.read_text(encoding="utf-8")
    if BEGIN in text and END in text:
        head = text.split(BEGIN)[0].rstrip("\n")
        tail = text.split(END, 1)[1]
        new = head + "\n\n" + block + tail
    else:
        new = text.rstrip("\n") + "\n\n" + block + "\n"
    if "--check" in sys.argv:
        if new != text:
            print("[gen_ai_ns] 过期：请运行 python tools/gen_ai_ns.py")
            return 1
        print("[gen_ai_ns] 已是最新（%d 个转发名）" % count)
        return 0
    if new == text:
        print("[gen_ai_ns] 无变化（%d 个转发名）" % count)
        return 0
    MAIN.write_text(new, encoding="utf-8", newline="\n")
    print("[gen_ai_ns] 已写入 %d 个转发名 → %s" % (count, MAIN))
    return 0


if __name__ == "__main__":
    sys.exit(main())