# -*- coding: utf-8 -*-
"""版本单一真源工具（5.17 起：全仓只有一个版本号文件）。

唯一真源：仓库根 `VERSION`。

其余出现版本号的地方分两类，本工具只碰第一类：

  1. **派生**——这一处写的必须是"当前发布版本"，由 VERSION 写入：
     打包脚本常量、`impor/ir.py` 的 `IR_VERSION`、`vscode-impor/package.json`、
     两个基线文件、自举编译器的版本行与横幅、README/README.en/claims 的当前版本行、
     RELEASE_NOTES 首行、语法规范文档的文件名与指向它的链接。
  2. **历史**——记录"这条能力属于哪一轮"，不随 VERSION 改写：
     CHANGELOG、`docs/releases/*`、源码注释里的 `5.17.3：`。见 `docs/versioning.md`。

用法：

    py -3.11 tools/version_sync.py --check       # 只校验（CI 用），有漂移退出 1
    py -3.11 tools/version_sync.py --apply       # 把 VERSION 写进所有派生物
    py -3.11 tools/version_sync.py --set 5.17    # 改 VERSION，再 apply
    py -3.11 tools/version_sync.py --print-names # 打印目录/包/文档应有的名字

规则分「必检」与「随树可选」两级：必检项在所有完整树里都必须命中，
可选项目在精简树（如只带运行时的镜像）里允许整条不出现。
它**不**会去改已经存在的目录名（那会断开桌面快捷方式与 .bat 里的绝对路径），
也不会碰已打好的 zip / vsix / exe —— 那些要重跑 `tools/pack_release.py` 才会变。
"""

import argparse
import glob
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# 允许 x.y 与 x.y.z 两种写法；5.17 这种两段式是当前口径
SEMVER = r"(\d+(?:\.\d+){1,2})"

# ---- 派生物清单：(路径, 正则, 替换模板, 是否必检) ----
# {v} 处填版本号；模板里若用 \g<1>，表示保留第一个分组
RULES = [
    ("impor/ir.py",
     r'IR_VERSION\s*=\s*"%s"' % SEMVER,
     'IR_VERSION = "{v}"', True),
    ("vscode-impor/package.json",
     r'"version"\s*:\s*"%s"' % SEMVER,
     '"version": "{v}"', True),
    ("tools/pack_release.py",
     r'(?m)^VER\s*=\s*"%s"' % SEMVER,
     'VER = "{v}"', True),
    ("tools/api_baseline.json",
     r'"version"\s*:\s*"%s"' % SEMVER,
     '"version": "{v}"', False),
    ("tools/ir_coverage_baseline.json",
     r'"updated"\s*:\s*"%s"' % SEMVER,
     '"updated": "{v}"', False),
    ("tools/verify_ir_coverage.py",
     r'"updated"\s*:\s*"%s"' % SEMVER,
     '"updated": "{v}"', False),
    ("bootstrap/imporc.impor",
     r"# 版本：v%s" % SEMVER,
     "# 版本：v{v}", True),
    ("bootstrap/imporc.impor",
     r"(print\(\"imporc \(Impor 自举编译器\) v)%s" % SEMVER,
     r"\g<1>{v}", True),
    ("README.md",
     r"(?<=版本：\*\*)%s(?=\*\*)" % SEMVER,
     "{v}", True),
    ("README.md",
     r"(?<=）：版本 )%s" % SEMVER,
     "{v}", False),
    ("README.md",
     r"docs/spec-%s\.md" % SEMVER,
     "docs/spec-{v}.md", False),
    ("README.en.md",
     r"(?<=Version: \*\*)%s(?=\*\*)" % SEMVER,
     "{v}", False),
    ("README.en.md",
     r"(?<=: version )%s" % SEMVER,
     "{v}", False),
    ("docs/claims.md",
     r"(?<=当前构建：)%s" % SEMVER,
     "{v}", False),
    ("docs/快速上手.md",
     r"docs/spec-%s\.md" % SEMVER,
     "docs/spec-{v}.md", False),
    ("tools/readme_firstscreen.py",
     r"docs/spec-%s\.md" % SEMVER,
     "docs/spec-{v}.md", False),
    ("RELEASE_NOTES.txt",
     r"(?m)^%s(?= )" % SEMVER,
     "{v}", False),
    # 更新清单：版本写错会让编辑器启动后误报"发现新版本"（新版号比当前小的情况也一样）
    ("site/update.json",
     r'"version"\s*:\s*"%s"' % SEMVER,
     '"version": "{v}"', False),
    ("site/update.json",
     r'"vsix"\s*:\s*"vscode-impor-%s\.vsix"' % SEMVER,
     '"vsix": "vscode-impor-{v}.vsix"', False),
    # 规范文档自身：路径里的版本随版本号走，所以用 {v} 占位
    ("docs/spec-{v}.md",
     r"(?m)^# Impor 语言规范 v%s" % SEMVER,
     "# Impor 语言规范 v{v}", False),
    ("docs/spec-{v}.md",
     r"Impor %s（`VERSION` 是唯一版本真源）" % SEMVER,
     "Impor {v}（`VERSION` 是唯一版本真源）", False),
]

SPEC_DIR = "docs"


def read_version(root=ROOT):
    path = os.path.join(root, "VERSION")
    with io.open(path, "r", encoding="utf-8-sig") as f:
        v = f.read().strip()
    if not re.match(r"^\d+(\.\d+){1,2}$", v):
        raise SystemExit("VERSION 内容不是 x.y 或 x.y.z：%r" % v)
    return v


def semver3(v):
    """把 5.17 补成 5.17.0。只有 VS Code 扩展清单这类强制 x.y.z 的地方用它。"""
    parts = v.split(".")
    while len(parts) < 3:
        parts.append("0")
    return ".".join(parts[:3])


def _read(path):
    with io.open(path, "r", encoding="utf-8", newline="") as f:
        return f.read()


def _write(path, text):
    with io.open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def spec_name(v):
    return "spec-%s.md" % v


def find_spec(root, v):
    """返回 (当前存在的 spec 文件名 或 None, 是否已是期望名字, 是否该有 spec)。"""
    docs = os.path.join(root, SPEC_DIR)
    if not os.path.isdir(docs):
        return None, True, False
    if os.path.isfile(os.path.join(docs, spec_name(v))):
        return spec_name(v), True, True
    cands = sorted(glob.glob(os.path.join(docs, "spec-*.md")))
    if len(cands) == 1:
        return os.path.basename(cands[0]), False, True
    return None, True, False


def scan(root=ROOT, version=None):
    """返回 [(rel, regex, 命中数, 是否一致, 是否必检)]。"""
    v = version or read_version(root)
    rows = []
    for rel, pattern, repl, required in RULES:
        relp = rel.replace("{v}", v)
        path = os.path.join(root, relp.replace("/", os.sep))
        if not os.path.isfile(path):
            rows.append((relp, pattern, 0, not required, required))
            continue
        text = _read(path)
        hits = re.findall(pattern, text)
        ok = bool(hits) and all((h[-1] if isinstance(h, tuple) else h) == v for h in hits)
        rows.append((relp, pattern, len(hits), ok, required))
    return rows


def apply(root=ROOT, version=None):
    v = version or read_version(root)
    changed = []
    for rel, pattern, tmpl, required in RULES:
        path = os.path.join(root, rel.replace("{v}", v).replace("/", os.sep))
        if not os.path.isfile(path):
            continue
        text = _read(path)
        new, n = re.subn(pattern, tmpl.replace("{v}", v), text)
        if n and new != text:
            _write(path, new)
            changed.append((rel.replace("{v}", v), n))
    old_spec, up_to_date, has_spec = find_spec(root, v)
    if old_spec and not up_to_date:
        src = os.path.join(root, SPEC_DIR, old_spec)
        dst = os.path.join(root, SPEC_DIR, spec_name(v))
        os.replace(src, dst)
        changed.append(("%s/%s → %s" % (SPEC_DIR, old_spec, spec_name(v)), 1))
    return changed


def main(argv=None):
    ap = argparse.ArgumentParser(description="Impor 版本单一真源")
    ap.add_argument("--root", default=ROOT)
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true", help="只校验，漂移则退出码 1")
    g.add_argument("--apply", action="store_true", help="把 VERSION 写进所有派生物")
    g.add_argument("--set", metavar="X.Y[.Z]", help="改 VERSION 并 apply")
    ap.add_argument("--print-names", action="store_true",
                    help="打印安装目录/备份目录/发布包/规范文档应有的名字")
    args = ap.parse_args(argv)

    if args.print_names:
        v = read_version(args.root)
        print("安装目录    : Impor %s" % v)
        print("备份目录    : Impor %s (备份-<YYYYMMDD>)" % v)
        print("发布包      : Impor-%s-Windows-x64.zip" % v)
        print("同步说明    : 同步说明-%s.md" % v)
        print("语法规范    : docs/%s" % spec_name(v))
        print("扩展清单    : %s（VS Code 要求 x.y.z，由 %s 补零派生）"
              % (semver3(v), v))
        return 0

    if args.set:
        if not re.match(r"^\d+(\.\d+){1,2}$", args.set):
            print("--set 需要 x.y 或 x.y.z，收到 %r" % args.set)
            return 2
        _write(os.path.join(args.root, "VERSION"), args.set + "\n")
        print("VERSION → %s" % args.set)

    v = read_version(args.root)
    if args.apply or args.set:
        changed = apply(args.root, v)
        if changed:
            for rel, n in changed:
                print("  %-40s %d 处 → %s" % (rel, n, v))
        else:
            print("  无需改动，全部已是 %s" % v)
        return 0

    # 默认 / --check
    bad = 0
    skipped = 0
    rows = scan(args.root, v)
    for rel, pattern, hits, ok, required in rows:
        if hits == 0:
            if required:
                print("  %-40s 文件在但规则未命中（必检规则！）" % rel)
                bad += 1
            else:
                skipped += 1
            continue
        if not ok:
            path = os.path.join(args.root, rel.replace("/", os.sep))
            vals = []
            if os.path.isfile(path):
                vals = [("".join(h) if isinstance(h, tuple) else h)
                        for h in re.findall(pattern, _read(path))]
            print("  %-40s %d 处与 VERSION 不一致：%s" % (rel, hits, ", ".join(vals)))
            bad += 1
    old_spec, up_to_date, has_spec = find_spec(args.root, v)
    if has_spec and not up_to_date:
        print("  %-40s 文件名未跟版本：%s，应为 %s"
              % (SPEC_DIR + "/" + (old_spec or "spec-*.md"), old_spec, spec_name(v)))
        bad += 1
    if bad:
        print("版本漂移：%d 处。跑 --apply 修正。" % bad)
        return 1
    print("版本一致：%s（%d 条规则，%d 条在该树不适用）" % (v, len(rows), skipped))
    return 0


if __name__ == "__main__":
    sys.exit(main())