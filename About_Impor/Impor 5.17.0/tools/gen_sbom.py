#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gen_sbom.py —— 生成 Impor 的 SBOM（软件物料清单）

为什么单人项目也要 SBOM：
    甲方安全评审第一个问题永远是「你这套东西由什么组成、有没有外部依赖」。
    拿不出一页清单，评审就停在第一轮。这份脚本把答案算出来，不靠手写。

产出：
    SBOM.json      —— 机器可读（简化版 CycloneDX 字段）
    docs/SBOM.md   —— 人读的一页纸

口径说明（重要）：
    - 只统计仓库内实际存在的文件，不联网、不解析 import 依赖图。
    - 「外部依赖」按「运行时会不会用到」分类：tcc 是随包工具链，系统 DLL 是 OS 提供的。
    - 编译期用了 gcc 的话，产物会不同（静态链接 strtod 等），所以 gcc 单独列为可选依赖。

用法：
    python tools/gen_sbom.py
    python tools/gen_sbom.py --root . --out SBOM.json
"""

import argparse
import hashlib
import json
import os
import sys

SKIP_DIRS = {
    ".git", "__pycache__", "_lab", "_archive_python", "_backup_en_first_20261214",
    "_backup_启动优化_20261205", "_图标备份_20261213", "_probe_mk", "_run_conformance",
    "_run_tmp", "build", "build_fast", "dist_fast", ".impor-cache",
}

TRACKED_EXT = {
    ".py": "python",
    ".impor": "impor",
    ".c": "c",
    ".h": "c-header",
    ".ps1": "powershell",
    ".cmd": "batch",
}

# 运行时/构建时真正会碰到的外部东西。这里写死是有意的：
# SBOM 要能被人一眼读完，不是把 PATH 里所有 DLL 都列一遍。
EXTERNAL = [
    {
        "name": "tcc (Tiny C Compiler)",
        "kind": "bundled-toolchain",
        "path": "impor/tcc/win32/tcc.exe",
        "note": "随包分发，用于 32 位产物；缺失时 build 退化为需要系统 gcc",
    },
    {
        "name": "Windows 系统 DLL (kernel32/user32/advapi32/ws2_32 等)",
        "kind": "os-provided",
        "path": None,
        "note": "由操作系统提供，不随包分发；FFI 白名单在 .impor/ffi_allow.json 内",
    },
    {
        "name": "certutil.exe",
        "kind": "os-provided",
        "path": None,
        "note": "仅 --sealed 打印 SHA-256 时调用；缺失时只少一行哈希，不影响产物",
    },
    {
        "name": "gcc (可选)",
        "kind": "optional-build-tool",
        "path": None,
        "note": "存在时 build 默认走 gcc -O2（产物更大但更快）；不存在则用随包 tcc",
    },
]


def sha256_of(path, limit=None):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=".")
    ap.add_argument("--out", default="SBOM.json")
    args = ap.parse_args()
    root = os.path.abspath(args.root)

    version = "unknown"
    vp = os.path.join(root, "VERSION")
    if os.path.exists(vp):
        with open(vp, encoding="utf-8") as f:
            version = f.read().strip()

    by_kind = {}
    total_lines = 0
    total_files = 0
    biggest = []
    skipped_generated = []

    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for fn in filenames:
            ext = os.path.splitext(fn)[1].lower()
            kind = TRACKED_EXT.get(ext)
            if not kind:
                continue
            p = os.path.join(dirpath, fn)
            try:
                size = os.path.getsize(p)
                with open(p, "r", encoding="utf-8", errors="ignore") as f:
                    lines = sum(1 for _ in f)
            except OSError:
                continue
            # 根目录下的大 .c 是 imporc 的转译产物（a.c / out2.c / hello.c 之类，
            # 每个三十多万行，内容是整个运行时展开），不是人手写的源码。
            # 把它们算进 SBOM 会让「C 占 60%」这种假结论出现在给甲方的一页纸上。
            rel0 = os.path.relpath(p, root).replace("\\", "/")
            # 三类「看起来是源码、其实是生成物」的东西，必须挡在统计外面，
            # 否则给甲方的第一个数字就是假的：
            #   1) ucd_tables.c —— Unicode 字符属性表，23 万行纯数据，机器生成
            #   2) out2.c       —— 每次 build 都会在 cwd 落一份的转译中间物
            #   3) 根目录大 .c  —— 同上，编译后残留
            if fn in ("ucd_tables.c", "out2.c"):
                skipped_generated.append((rel0, size))
                continue
            if "/" not in rel0 and ext == ".c" and size > 51200:
                skipped_generated.append((rel0, size))
                continue
            rel = os.path.relpath(p, root).replace("\\", "/")
            e = by_kind.setdefault(kind, {"files": 0, "lines": 0, "bytes": 0})
            e["files"] += 1
            e["lines"] += lines
            e["bytes"] += size
            total_lines += lines
            total_files += 1
            biggest.append((lines, rel))

    biggest.sort(reverse=True)

    components = []
    for kind, st in sorted(by_kind.items(), key=lambda kv: -kv[1]["lines"]):
        components.append({
            "type": "source-collection",
            "language": kind,
            "files": st["files"],
            "lines": st["lines"],
            "bytes": st["bytes"],
            "share_of_lines": round(st["lines"] / total_lines * 100, 1) if total_lines else 0,
        })

    artifacts = []
    for rel in ("impor_native.exe", "impor/imporc.exe", "dist/ImporPortable.exe",
                "impor/tcc/win32/tcc.exe"):
        p = os.path.join(root, rel.replace("/", os.sep))
        if os.path.exists(p):
            artifacts.append({"path": rel, "bytes": os.path.getsize(p), "sha256": sha256_of(p)})

    sbom = {
        "bomFormat": "Impor-SBOM",
        "specVersion": "1.0",
        "metadata": {
            "component": "Impor (I++)",
            "version": version,
            "note": "生成方式：python tools/gen_sbom.py（离线、不解析依赖图）",
        },
        "source": {
            "files": total_files,
            "lines": total_lines,
            "components": components,
            "largest": [{"lines": n, "path": p} for n, p in biggest[:10]],
        },
        "artifacts": artifacts,
        "externalDependencies": EXTERNAL,
        "buildProperties": {
            "networkRequired": False,
            "telemetry": False,
            "reproducibleCanonical": "see tools/repro_build.ps1",
            "sealedDelivery": "impor build --sealed",
        },
        "excludedGeneratedC": [
            {"path": p, "bytes": s} for p, s in sorted(skipped_generated)
        ],
    }

    out = os.path.join(root, args.out)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(sbom, f, ensure_ascii=False, indent=2)

    # 人读版
    md = []
    md.append("# SBOM —— Impor 由什么组成\n")
    md.append("> 由 `tools/gen_sbom.py` 自动生成，勿手改。版本 %s\n" % version)
    md.append("## 源码构成\n")
    md.append("| 语言 | 文件 | 行数 | 占比 |")
    md.append("|---|---:|---:|---:|")
    for c in components:
        md.append("| %s | %d | %d | %.1f%% |" % (c["language"], c["files"], c["lines"], c["share_of_lines"]))
    md.append("| **合计** | **%d** | **%d** | 100%% |" % (total_files, total_lines))
    md.append("\n## 发布产物\n")
    md.append("| 文件 | 字节 | SHA-256 |")
    md.append("|---|---:|---|")
    for a in artifacts:
        md.append("| `%s` | %d | `%s` |" % (a["path"], a["bytes"], a["sha256"]))
    md.append("\n## 外部依赖\n")
    md.append("| 名称 | 类型 | 路径 | 说明 |")
    md.append("|---|---|---|---|")
    for d in EXTERNAL:
        md.append("| %s | %s | %s | %s |" % (d["name"], d["kind"], d["path"] or "—", d["note"]))
    md.append("\n## 构建属性\n")
    md.append("- 构建过程无需联网：`--offline` 下零外连\n- 无遥测\n- 可复现：`tools/repro_build.ps1`\n- 密封交付：`impor build --sealed`\n")
    if skipped_generated:
        md.append("\n## 未计入的转译产物\n")
        md.append("以下文件是 imporc 生成的 C 展开（内容是整个运行时），**不是手写源码**，因此不计入上面的构成统计：\n")
        md.append("| 文件 | 字节 |\n|---|---:|")
        for p, s in sorted(skipped_generated):
            md.append("| `%s` | %d |" % (p, s))
        md.append("")

    mdp = os.path.join(root, "docs", "SBOM.md")
    os.makedirs(os.path.dirname(mdp), exist_ok=True)
    with open(mdp, "w", encoding="utf-8") as f:
        f.write("\n".join(md))

    print("SBOM 已生成：%s（%d 文件 / %d 行）" % (out, total_files, total_lines))
    print("人读版：%s" % mdp)
    return 0


if __name__ == "__main__":
    sys.exit(main())
