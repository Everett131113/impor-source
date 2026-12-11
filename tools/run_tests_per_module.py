# -*- coding: utf-8 -*-
"""逐模块跑测试，把崩溃隔离到单个模块。

run_tests.py 全量跑时进程会以 0xC00000FD（栈溢出）整个死掉，一个模块的崩溃
会连带吞掉后面所有模块的结果和汇总。这里每个模块单独起一个进程，记录：
    rc      退出码（-1073741571 = 0xC00000FD 栈溢出，-1073741819 = 访问冲突）
    ok/fail 统计
    fails   失败用例的完整 id

用法：
    python tools/run_tests_per_module.py            # 全部模块
    python tools/run_tests_per_module.py -j 3       # 3 个并发
    python tools/run_tests_per_module.py --skip test_conformance,test_impor
"""
import argparse
import concurrent.futures
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = os.path.join(ROOT, "tests")
PY = sys.executable or "python"

CRASH_CODES = {
    -1073741571: "STACK_OVERFLOW(0xC00000FD)",
    -1073741819: "ACCESS_VIOLATION(0xC0000005)",
    -1073740791: "STACK_BUFFER_OVERRUN(0xC0000409)",
}


def modules():
    names = [f[:-3] for f in os.listdir(TESTS)
             if f.startswith("test_") and f.endswith(".py")]
    return sorted("tests." + n for n in names)


def run_one(mod, timeout):
    try:
        r = subprocess.run([PY, "-u", "-X", "faulthandler", "-m", "unittest", mod],
                           cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=timeout)
        out = (r.stdout or "") + (r.stderr or "")
        rc = r.returncode
    except subprocess.TimeoutExpired as exc:
        out = ((exc.stdout or b"").decode("utf-8", "replace")
               + (exc.stderr or b"").decode("utf-8", "replace")) if isinstance(exc.stdout, bytes) else (exc.stdout or "")
        rc = "TIMEOUT"

    fails = []
    ran = ""
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("FAIL: ") or s.startswith("ERROR: "):
            fails.append(s)
        elif s.startswith("Ran "):
            ran = s
    crash = CRASH_CODES.get(rc, "") if isinstance(rc, int) else ""
    return {"module": mod, "rc": rc, "crash": crash, "ran": ran, "fails": fails,
            "tail": "\n".join(out.strip().splitlines()[-8:])}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-j", "--jobs", type=int, default=3)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--skip", default="")
    ap.add_argument("--only", default="")
    args = ap.parse_args()

    skip = {s.strip() for s in args.skip.split(",") if s.strip()}
    mods = [m for m in modules() if m.split(".")[-1] not in skip]
    if args.only:
        mods = [m for m in mods if args.only in m]

    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futs = {pool.submit(run_one, m, args.timeout): m for m in mods}
        for fut in concurrent.futures.as_completed(futs):
            res = fut.result()
            results.append(res)
            flag = res["crash"] or ("" if res["rc"] in (0,) else "rc=%s" % res["rc"])
            print("%-42s %-26s %-18s %s" % (res["module"], res["ran"], flag or "OK",
                                            ("%d 失败" % len(res["fails"])) if res["fails"] else ""),
                  flush=True)

    results.sort(key=lambda r: r["module"])
    crashed = [r for r in results if r["crash"]]
    failed = [r for r in results if r["fails"]]
    print("\n===== 汇总 =====")
    print("模块 %d 个：崩溃 %d，有失败 %d" % (len(results), len(crashed), len(failed)))
    for r in crashed:
        print("\n[崩溃] %s  %s" % (r["module"], r["crash"]))
        print(r["tail"])
    for r in failed:
        print("\n[失败] %s" % r["module"])
        for f in r["fails"]:
            print("   " + f)

    with open(os.path.join(ROOT, "_per_module_result.json"), "w", encoding="utf-8") as fh:
        json.dump(results, fh, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    sys.exit(main())