#!/usr/bin/env python3
"""Extract the 55-keyword reference from the Impor textbook into machine-readable JSON.

Reads:  textbook markdown (default: the highlighted textbook on the Desktop)
Writes: ai/keywords.json (next to this script's parent dir)

The JSON is derived ONLY from textbook text; it invokes no backend. Any behaviour
that may have drifted since the textbook was written must be re-verified against
the runtime before it is used as a conformance assertion -- see
conformance/pitfalls.json, field `verified`.
"""
import argparse
import html
import json
import re
import sys
from pathlib import Path

STATUS_MAP = {"可用": "available", "半可用": "partial", "未实现": "unimplemented"}

CHAPTER_RE = re.compile(r"^##\s*第\s*(\d+)\s*章\s+(.+?)\s*【(可用|半可用|未实现)】\s*$")
FENCE_RE = re.compile(r"^```(\w*)\s*$")
PRE_BLOCK_RE = re.compile(r"<pre\b.*?<code>(.*?)</code></pre>", re.S)
BACKTICK_WORD_RE = re.compile(r"^\|\s*`([^`]+)`")


def strip_tags(s: str) -> str:
    s = re.sub(r"<[^>]+>", "", s)
    return html.unescape(s).strip()


def md_inline(s: str) -> str:
    return strip_tags(s).replace("**", "").strip()


def find_fences(lines):
    fences, i, n = [], 0, len(lines)
    while i < n:
        if FENCE_RE.match(lines[i]):
            j = i + 1
            body = []
            while j < n and not FENCE_RE.match(lines[j]):
                body.append(lines[j])
                j += 1
            fences.append({"line": i, "body": body})
            i = j + 1
        else:
            i += 1
    return fences


def section_index(lines, marker):
    for i, ln in enumerate(lines):
        if marker in ln:
            return i
    return -1


def parse_chapter(lines, title_line, num, rest, status_zh):
    keyword, _, headline = rest.partition("：")
    keyword = keyword.strip()
    headline = strip_tags(headline.strip())

    summary = ""
    m = re.search(r"\*\*一句话\*\*[：:]\s*(.+)", title_line and "\n".join(lines) or "")
    for ln in lines:
        mm = re.search(r"\*\*一句话\*\*[：:]\s*(.+)", ln)
        if mm:
            summary = strip_tags(mm.group(1))
            break

    fences = find_fences(lines)

    # syntax = first fenced block after the **形状** marker
    shape_i = section_index(lines, "**形状**")
    syntax, syntax_lang, syntax_fence_line = "", "", -1
    if shape_i >= 0:
        for f in fences:
            if f["line"] > shape_i:
                syntax_fence_line = f["line"]
                syntax = "\n".join(f["body"]).rstrip()
                break

    # workaround block after **替代方案**
    alt_i = section_index(lines, "**替代方案**")
    workaround, workaround_code, workaround_fence_line = "", "", -1
    if alt_i >= 0:
        end = len(lines)
        for k in range(alt_i + 1, len(lines)):
            if re.match(r"^\*\*[^*]+\*\*[：:]", lines[k]):
                end = k
                break
        alt_joined = "\n".join(lines[alt_i + 1:end])
        pre_codes = PRE_BLOCK_RE.findall(alt_joined)
        if pre_codes:
            workaround_code = strip_tags(pre_codes[0])
        if not workaround_code:
            for f in fences:
                if alt_i < f["line"] < end:
                    workaround_fence_line = f["line"]
                    workaround_code = "\n".join(f["body"]).rstrip()
                    break
        alt_head = ""
        mh = re.search(r"\*\*替代方案\*\*[：:]\s*(.+)", lines[alt_i])
        if mh:
            alt_head = md_inline(mh.group(1))
        kept = []
        for ln in PRE_BLOCK_RE.sub("", alt_joined).splitlines():
            if FENCE_RE.match(ln) or "<pre" in ln or "<span" in ln or "<code" in ln:
                continue
            t = md_inline(ln)
            if t:
                kept.append(t)
        if alt_head:
            kept.insert(0, alt_head)
        workaround = "\n".join(kept).strip()

    # pitfalls list between **坑** and the next **撞谁** / end
    pit_i = section_index(lines, "**坑**")
    see_i = section_index(lines, "**撞谁**")
    pitfalls = []
    if pit_i >= 0:
        end = see_i if see_i > pit_i else len(lines)
        for ln in lines[pit_i + 1:end]:
            mm = re.match(r"^\s*\d+\.\s*(.+)", ln)
            if mm:
                pitfalls.append(md_inline(mm.group(1)))

    see_also = ""
    if see_i >= 0:
        mm = re.search(r"\*\*撞谁\*\*[：:]\s*(.+)", lines[see_i])
        if mm:
            rest = mm.group(1)
            bk = re.search(r"`([^`]+)`", rest)
            if bk:
                see_also = strip_tags(bk.group(1))
            else:
                see_also = strip_tags(re.split(r"[，。,]", rest)[0])

    # example code from the first <pre><code> block
    example_code = ""
    pm = PRE_BLOCK_RE.search("\n".join(lines))
    if pm:
        example_code = strip_tags(pm.group(1))

    # observed outputs: every fence except the syntax fence
    observed = []
    for f in fences:
        if f["line"] == syntax_fence_line or f["line"] == workaround_fence_line:
            continue
        body = "\n".join(f["body"]).rstrip()
        if body and body not in observed:
            observed.append(body)

    return {
        "chapter": int(num),
        "keyword": keyword,
        "status": STATUS_MAP[status_zh],
        "status_zh": status_zh,
        "headline": headline,
        "summary": summary,
        "syntax": syntax or None,
        "example_code": example_code or None,
        "observed_outputs": observed,
        "pitfalls": pitfalls,
        "workaround": workaround or None,
        "workaround_code": workaround_code or None,
        "see_also": see_also or None,
        "source": {"file": "Impor从入门到精通-高亮版.md", "line": title_line},
    }


def parse_rollup(lines):
    """Parse the end-of-book four-bucket table: direct / rewrite / conditional / avoid."""
    buckets = {"direct": set(), "rewrite": set(), "conditional": set(), "avoid": set()}
    titles = {
        "direct": "能直接用的",
        "rewrite": "换个写法就能用的",
        "conditional": "要看情况的",
        "avoid": "现在别碰的",
    }
    for bucket, title in titles.items():
        anchor = section_index(lines, title)
        if anchor < 0:
            continue
        i = anchor + 1
        while i < len(lines) and i < anchor + 25:
            if FENCE_RE.match(lines[i]):
                if bucket == "direct":
                    j = i + 1
                    while j < len(lines) and not FENCE_RE.match(lines[j]):
                        for w in re.split(r"[\s,，、]+", lines[j]):
                            w = w.strip()
                            if w:
                                buckets[bucket].add(w)
                        j += 1
                break
            m = BACKTICK_WORD_RE.match(lines[i])
            if m:
                buckets[bucket].add(m.group(1).strip())
            i += 1
    return buckets


def main():
    ap = argparse.ArgumentParser()
    default_rt = Path(__file__).resolve().parent.parent.parent
    ap.add_argument("--book", default=r"C:\Users\41482\Desktop\Impor_Master_Files\Impor_From_Zero_to_Mastery\Impor_From_Zero_to_Mastery-高亮版.md")
    ap.add_argument("--out", default=str(Path(__file__).resolve().parent.parent / "keywords.json"))
    ap.add_argument("--runtime", default=str(default_rt))
    args = ap.parse_args()

    book = Path(args.book)
    lines = book.read_text(encoding="utf-8").splitlines()

    chapters = []
    cur = []
    cur_meta = None
    pending = None

    def flush():
        if cur_meta is not None:
            chapters.append(parse_chapter(cur, *cur_meta))

    for idx, ln in enumerate(lines, start=1):
        m = CHAPTER_RE.match(ln)
        if m:
            flush()
            cur = []
            cur_meta = (idx, m.group(1), m.group(2), m.group(3))
        elif ln.startswith("## 卷末") or (ln.startswith("## ") and cur_meta is not None and not CHAPTER_RE.match(ln)):
            flush()
            cur_meta = None
            cur = []
        elif cur_meta is not None:
            cur.append(ln)
    flush()

    buckets = parse_rollup(lines)
    bucket_of = {}
    for b, words in buckets.items():
        for w in words:
            bucket_of[w] = b

    keywords = []
    textbook_set, rollup_set = set(), set()
    for ch in chapters:
        kw = ch["keyword"]
        textbook_set.add(kw)
        ch["bucket"] = bucket_of.get(kw)
        keywords.append(ch)
    for words in buckets.values():
        rollup_set |= words

    mismatches = {
        "in_textbook_not_in_rollup": sorted(textbook_set - rollup_set),
        "in_rollup_not_in_textbook": sorted(rollup_set - textbook_set),
    }

    by_status, by_bucket = {}, {}
    for ch in keywords:
        by_status[ch["status"]] = by_status.get(ch["status"], 0) + 1
        by_bucket[ch["bucket"] or "unclassified"] = by_bucket.get(ch["bucket"] or "unclassified", 0) + 1

    doc = {
        "meta": {
            "schema_version": "1.0",
            "purpose": "Machine-readable keyword reference for AI spec retrieval and the docs site. "
                       "Derived from textbook prose only; verify against the runtime before using as a conformance assertion.",
            "status_legend": {
                "available": "可用 -- works on the current backend",
                "partial": "半可用 -- works in one shape / backend only",
                "unimplemented": "未实现 -- not implemented; use the recorded workaround",
            },
            "bucket_legend": {
                "direct": "卷末表：能直接用",
                "rewrite": "卷末表：换个写法就能用",
                "conditional": "卷末表：要看情况",
                "avoid": "卷末表：现在别碰",
            },
            "source": {"book": book.name, "runtime_root": args.runtime},
            "field_notes": {
                "status": "章标题【】实测状态；bucket 是卷末四档汇总，两套口径不同，均保留并溯源。",
                "workaround": "教材『替代方案』小节原文；partial 关键字的受限形状与绕行见 summary 与 pitfalls。",
                "observed_outputs": "教材记载的输出/诊断，可能滞后于现行后端；作为 conformance 断言前必须用 impor_native.exe run 复核。",
                "pitfalls": "本章陷阱清单原文，已结构化供 AI 规格检索；现行行为对照见 conformance/pitfalls.json。",
            },
        },
        "keywords": keywords,
        "coverage": {
            "total": len(keywords),
            "by_status": by_status,
            "by_bucket": by_bucket,
            "rollup_mismatches": mismatches,
        },
    }

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(doc, ensure_ascii=False, indent=2), encoding="utf-8")

    print(f"chapters={len(keywords)} by_status={by_status} by_bucket={by_bucket}")
    if mismatches["in_textbook_not_in_rollup"]:
        print("WARN textbook-only:", mismatches["in_textbook_not_in_rollup"], file=sys.stderr)
    if mismatches["in_rollup_not_in_textbook"]:
        print("WARN rollup-only:", mismatches["in_rollup_not_in_textbook"], file=sys.stderr)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
