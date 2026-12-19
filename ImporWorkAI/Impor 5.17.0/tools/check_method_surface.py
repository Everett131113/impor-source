# -*- coding: utf-8 -*-
"""方法面一致性门禁（v5.23）。

为什么需要这个脚本：
    解释器的方法表是「借 Python 的」，原生后端的方法表是 c_runtime.c 里手写的一串
    if (strcmp(m, "..."))。两边各自长各自的，就会出现
        s.join([...])   解释器正常 → 编成 exe 报 E1006
    这种「一边能跑、一边报错」的裂缝，而且只有用户真的用到才会发现。

这个脚本只做三件快事（不编译、不运行，1 秒内跑完）：
    1. 从 c_runtime.c 抓出「字符串 / 数组」两张对外公布的方法清单；
    2. 从 interpreter.py 抓出同两张清单（_STR_METHODS / _ARR_METHODS）；
    3. 两边逐名对账，并且要求 c_runtime.c 里真有 strcmp(m, "名字") 的分支、
       解释器侧真能在 Python 的类型上找到（或走别名表）。

用法：
    python tools/check_method_surface.py          # 不一致则退出码 1
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT_PATH = os.path.join(ROOT, "impor", "c_runtime.c")
IT_PATH = os.path.join(ROOT, "impor", "interpreter.py")

# 解释器侧不是 Python 原生名字、由 interpreter.py 的别名分支提供的那些
IT_ALIASES = {
    "str": {"trim", "starts_with", "ends_with"},
    "arr": {"push", "len", "size", "sort"},
}


def _split_catalog(text):
    """把 'upper lower trim/strip' 拆成单词；a/b 形式两边都算。"""
    out = []
    for tok in text.split():
        for part in tok.split("/"):
            part = part.strip()
            if part:
                out.append(part)
    return out


def rt_catalog(src, type_word):
    # 清单在 C 里常常被拆成多个相邻字符串字面量（编译器自动拼接），
    # 所以要把这条调用里除类型名之外的所有字面量都收进来。
    for m in re.finditer(r'rt_throw_unknown_method\(\s*"([^"]+)"(.*?)\)\s*;', src, re.S):
        if m.group(1) != type_word:
            continue
        lits = re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(2))
        return _split_catalog(" ".join(lits))
    return None


def it_catalog(src, const_name):
    m = re.search(const_name + r"\s*=\s*\((.*?)\)\n", src, re.S)
    if not m:
        return None
    text = " ".join(re.findall(r'"([^"]*)"', m.group(1)))
    return _split_catalog(text)


def main():
    rt = open(RT_PATH, encoding="utf-8").read()
    it = open(IT_PATH, encoding="utf-8").read()

    problems = []
    pairs = [
        ("字符串", "str", rt_catalog(rt, "字符串"), it_catalog(it, "_STR_METHODS")),
        ("数组", "arr", rt_catalog(rt, "数组"), it_catalog(it, "_ARR_METHODS")),
    ]
    for label, key, rt_list, it_list in pairs:
        if not rt_list:
            problems.append("%s：c_runtime.c 里找不到对外方法清单" % label)
            continue
        if not it_list:
            problems.append("%s：interpreter.py 里找不到 _%s 清单" % (label, key.upper()))
            continue

        for name in rt_list:
            # 清单是「对外宣称」，这里要求真有对应分派分支，避免清单吹牛。
            if not re.search(r'strcmp\(m,\s*"%s"\)' % re.escape(name), rt):
                problems.append("%s.%s：清单里有、c_runtime.c 里没有实现分支" % (label, name))
        for name in it_list:
            if name in IT_ALIASES[key]:
                continue
            base = str if key == "str" else list
            if not hasattr(base, name):
                problems.append("%s.%s：解释器清单里有、Python 类型上没有也没写别名" % (label, name))

        only_rt = sorted(set(rt_list) - set(it_list))
        only_it = sorted(set(it_list) - set(rt_list))
        for name in only_rt:
            problems.append("%s.%s：只有原生有（解释器会报 E1006）" % (label, name))
        for name in only_it:
            problems.append("%s.%s：只有解释器有（编成 exe 会报 E1006）" % (label, name))
        print("%-4s 原生 %2d 个 / 解释器 %2d 个" % (label, len(rt_list), len(it_list)))

    if problems:
        print("\n不一致 %d 处：" % len(problems))
        for p in problems:
            print("  - " + p)
        return 1
    print("\n方法面一致：两张表逐名对得上。")
    return 0


if __name__ == "__main__":
    sys.exit(main())