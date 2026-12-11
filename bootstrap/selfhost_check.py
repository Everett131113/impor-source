# -*- coding: utf-8 -*-
"""Impor (I++) v4.6 自举闭环验证
================================
验证「编译器用 Impor 语言自身编写，不再依赖 Python」：

  种子  bootstrap/imporc.impor     —— Impor 语言写成的编译器（读 imporc_args.txt → out2.c/out2.exe）
  A     impor/imporc.exe           —— 纯 C 原生编译器（预编译引导器）
  B     imporc_self.exe            —— 用 A 产出的 out2.c + 64 位 gcc 编出的编译器
  C     由 B 编译种子得到的编译器（out2.exe）
  D     由 C 编译种子得到的编译器

v4.6 的关键改动：**自举链全程 64 位**。
  32 位 tcc 产物只有 2GB 用户地址空间，而 Impor 版编译器编译本种子时
  Private 峰值实测约 2.01GB（拼接 C 源码的 O(n²) 复制），正好撞上限，
  报 `MemoryError: 内存不足 [E1013]`（第 0 行、调用栈只有 <main>）。
  改法：A 产出的 out2.c 用 64 位 gcc 编成 B；种子内编译产物改走
  bootstrap/cc64.bat（优先 gcc，找不到再回退 tcc）。

自举成立判据：B / C / D 对同一输入（种子源码）产生逐字节相同的 C 产物。
运行：cd 仓库根；py -3.11 bootstrap/selfhost_check.py
"""
import hashlib
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import time

STACK = 64 * 1024 * 1024


def sha256(path):
    """产物指纹：让"逐字节一致"这句话变成可核对的一串十六进制。"""
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def patch_stack_exe(path, size=STACK):
    """把 PE 头 SizeOfStackReserve 调到 64MB（默认 1–2MB，编译大文件会栈溢出）。"""
    try:
        with open(path, 'rb+') as f:
            head = f.read(0x200)
            e_lfanew = struct.unpack_from('<I', head, 0x3C)[0]
            opt = e_lfanew + 4 + 20
            magic = struct.unpack_from('<H', head, opt)[0]
            if magic == 0x10B:
                off, fmt = opt + 0x48, '<I'
            elif magic == 0x20B:
                off, fmt = opt + 0x48, '<Q'
            else:
                return False
            f.seek(off)
            f.write(struct.pack(fmt, size))
            return True
    except Exception:
        return False


BASE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # 仓库根
SEED = os.path.join(BASE, 'bootstrap', 'imporc.impor')
IMPORC = os.path.join(BASE, 'impor', 'imporc.exe')
SELF = os.path.join(BASE, 'imporc_self.exe')
ARG = os.path.join(BASE, 'arg_script.impor')
OUT2C = os.path.join(BASE, 'out2.c')
OUT2EXE = os.path.join(BASE, 'out2.exe')
T = os.environ.get('TEMP', '.')
GCC = os.environ.get('IMPOR_GCC') or shutil.which('gcc')
# v5.17.3：tcc 包自带 x86_64 后端，没有 MinGW 的机器也能跑通 64 位自举链
TCC64 = os.path.join(BASE, 'impor', 'tcc', 'win32', 'x86_64-win32-tcc.exe')


def cc_compile(src, out):
    """优先 gcc；没有就退到随包的 64 位 tcc（同样是 64 位产物，不再撞 2GB）。

    v5.19：参数必须与 bootstrap/cc64.bat 完全一致，否则 B（这里编的）与 C/D（种子自己
    调的 cc64.bat 编的）会因栈保留大小不同、PE 时间戳不同而哈希分叉，"逐字节一致"就
    只对 C 文本成立。TDM gcc 4.8.1 的 ld 不支持 --no-insert-timestamp，所以可复现性
    由随包 x86_64 tcc 保证（tcc 写 0 时间戳）；gcc 分支只保证语义一致。
    """
    if GCC:
        return subprocess.run([GCC, '-std=c99', '-O0', '-o', out, src],
                              capture_output=True, text=True, cwd=BASE, timeout=1800)
    if os.path.exists(TCC64):
        return subprocess.run([TCC64, src, '-o', out, '-Wl,-stack,67108864'],
                              capture_output=True, text=True, cwd=BASE, timeout=1800)
    return None


def run(cmd):
    last = None
    for _ in range(3):
        try:
            return subprocess.run(cmd, capture_output=True, text=True, cwd=BASE, timeout=1800)
        except PermissionError as exc:
            last = exc
            time.sleep(2)
    raise last


def prep_seed():
    with io.open(os.path.join(BASE, 'imporc_args.txt'), 'w', encoding='utf-8') as f:
        f.write('build arg_script.impor\n')
    shutil.copyfile(SEED, ARG)


def main():
    os.chdir(BASE)
    results = []
    ev = {'gcc': GCC, 'steps': {}}

    def step(name, ok, detail=''):
        results.append(ok)
        print(('✓' if ok else '✗') + ' ' + name + ('  ' + detail if detail else ''))

    if not GCC and not os.path.exists(TCC64):
        print('✗ 既找不到 64 位 gcc，也没有随包的 x86_64-win32-tcc.exe')
        return 1
    if GCC:
        os.environ['PATH'] = os.path.dirname(GCC) + os.pathsep + os.environ.get('PATH', '')
        print('使用 gcc：%s' % GCC)
    else:
        print('使用随包 64 位 tcc：%s' % TCC64)

    # ---- Step 1：A 产出种子 C 源码，编成 64 位 B ----
    prep_seed()
    r = run([IMPORC])
    ok = r.returncode == 0 and os.path.exists(OUT2C)
    if ok:
        r2 = cc_compile(OUT2C, SELF)
        ok = r2 is not None and r2.returncode == 0 and os.path.exists(SELF)
        if ok:
            ok = patch_stack_exe(SELF)
            if ok:
                # 留一份在 %TEMP%，后面做 B/C/D 二进制比对（现场清理会删掉仓库根的那份）
                shutil.copyfile(SELF, os.path.join(T, 'imporc_self_copy.exe'))
        else:
            print('  cc:', ((r2.stderr or '') if r2 is not None else '(无可用编译器)')[-800:])
    step('A 产出 out2.c → gcc 编 64 位 B（imporc_self.exe）', ok,
         '(%d 字节 C)' % os.path.getsize(OUT2C) if os.path.exists(OUT2C) else '')
    if ok:
        ev['steps']['A_out2_c'] = {'sha256': sha256(OUT2C), 'bytes': os.path.getsize(OUT2C)}
        ev['steps']['B_exe'] = {'sha256': sha256(SELF), 'bytes': os.path.getsize(SELF)}
    if not ok:
        print('  rc:', r.returncode, 'stdout:', (r.stdout or '')[-800:], 'stderr:', (r.stderr or '')[-800:])
        return 1

    # ---- Step 2：B 编译种子 → out2.c / out2.exe（C） ----
    prep_seed()
    r = run([SELF])
    ok = r.returncode == 0 and os.path.exists(OUT2C) and os.path.exists(OUT2EXE)
    if ok:
        ok = patch_stack_exe(OUT2EXE)
    step('B 编译种子 → C（out2.exe，64 位）', ok)
    if not ok:
        print('  rc:', r.returncode)
        print('  stderr:', (r.stderr or '')[-800:])
        return 1
    b_size = os.path.getsize(OUT2C)
    shutil.copyfile(OUT2C, os.path.join(T, 'sb_b.c'))
    shutil.copyfile(OUT2EXE, os.path.join(T, 'sb_c.exe'))
    patch_stack_exe(os.path.join(T, 'sb_c.exe'))
    with io.open(OUT2C, encoding='utf-8', errors='replace') as f:
        nfn = f.read().count('static Val c_')
    print('  B 产物 out2.c：%d 字节，%d 个 static Val c_ 函数' % (b_size, nfn))
    ev['steps']['B_out2_c'] = {'sha256': sha256(OUT2C), 'bytes': b_size}
    ev['steps']['C_exe'] = {'sha256': sha256(os.path.join(T, 'sb_c.exe')),
                            'bytes': os.path.getsize(os.path.join(T, 'sb_c.exe'))}

    # ---- Step 3：C 编译种子 → 新 out2.c，与 B 产物逐字节对比 ----
    prep_seed()
    r = run([os.path.join(T, 'sb_c.exe')])
    ok = r.returncode == 0 and os.path.exists(OUT2C)
    if ok:
        shutil.copyfile(OUT2C, os.path.join(T, 'sb_c.c'))
        a = io.open(os.path.join(T, 'sb_b.c'), encoding='utf-8', errors='replace').read()
        b = io.open(os.path.join(T, 'sb_c.c'), encoding='utf-8', errors='replace').read()
        same = a == b
        step('C 编译种子产物与 B 逐字节一致（自举成立）', same, '(%d 字节)' % len(a))
        ev['steps']['C_out2_c'] = {'sha256': sha256(OUT2C), 'bytes': os.path.getsize(OUT2C)}
    else:
        step('C 编译种子 → 产物', False)
        print('  stderr:', (r.stderr or '')[-800:])
        return 1

    # ---- Step 4：D（C 的产物）编译种子，跨代稳定 ----
    shutil.copyfile(OUT2EXE, os.path.join(T, 'sb_d.exe'))
    patch_stack_exe(os.path.join(T, 'sb_d.exe'))
    prep_seed()
    r = run([os.path.join(T, 'sb_d.exe')])
    ok = r.returncode == 0 and os.path.exists(OUT2C)
    if ok:
        shutil.copyfile(OUT2C, os.path.join(T, 'sb_d.c'))
        a = io.open(os.path.join(T, 'sb_c.c'), encoding='utf-8', errors='replace').read()
        b = io.open(os.path.join(T, 'sb_d.c'), encoding='utf-8', errors='replace').read()
        step('D 编译种子产物与 C 逐字节一致（跨代稳定）', a == b)
        ev['steps']['D_out2_c'] = {'sha256': sha256(OUT2C), 'bytes': os.path.getsize(OUT2C)}
        shutil.copyfile(os.path.join(T, 'sb_d.exe'), os.path.join(T, 'sb_d_keep.exe'))
    else:
        step('D 编译种子 → 产物', False)
        print('  stderr:', (r.stderr or '')[-800:])
        return 1

    # ---- Step 5：三代编译器**二进制**逐字节一致（v5.19 新增） ----
    # 只比 C 文本还不够：两份 C 相同，PE 里的链接时间戳不同，B/C/D 的 exe 哈希仍会分叉。
    exes = {}
    for key, p in (('B_exe', os.path.join(T, 'imporc_self_copy.exe')),
                   ('C_exe', os.path.join(T, 'sb_c.exe')),
                   ('D_exe', os.path.join(T, 'sb_d_keep.exe'))):
        if os.path.exists(p):
            exes[key] = sha256(p)
    if len(exes) == 3:
        same_exe = len(set(exes.values())) == 1
        step('B / C / D 三代编译器二进制逐字节一致', same_exe,
             '(%d 字节)' % os.path.getsize(os.path.join(T, 'sb_c.exe')))
        if not same_exe:
            for k, v in exes.items():
                print('  %-6s %s  %d 字节' % (k, v[:32] + '…',
                                             os.path.getsize(os.path.join(T, {
                                                 'B_exe': 'imporc_self_copy.exe',
                                                 'C_exe': 'sb_c.exe',
                                                 'D_exe': 'sb_d_keep.exe'}[k]))))
            ev['exe_identical'] = False
        else:
            ev['exe_identical'] = True
        for k, v in exes.items():
            ev['steps'][k] = {'sha256': v,
                              'bytes': os.path.getsize(os.path.join(T, {
                                  'B_exe': 'imporc_self_copy.exe',
                                  'C_exe': 'sb_c.exe',
                                  'D_exe': 'sb_d_keep.exe'}[k]))}
    else:
        step('B / C / D 三代编译器二进制逐字节一致', False, '(缺产物)')
        ev['exe_identical'] = False

    # ---- 清理现场 ----
    for f in ('out2.c', 'out2.exe', 'imporc_self.exe', 'arg_script.impor',
              'imporc_args.txt', 'out2_tcc.exe'):
        p = os.path.join(BASE, f)
        if os.path.exists(p):
            os.remove(p)

    all_ok = all(results)
    # ---- 指纹表：把"逐字节一致"落成可核对的哈希 ----
    print('\n产物指纹（sha256）：')
    for k in ('A_out2_c', 'B_out2_c', 'C_out2_c', 'D_out2_c', 'B_exe', 'C_exe'):
        d = ev['steps'].get(k)
        print('  %-9s %s  %d 字节' % (k, (d['sha256'][:32] + '…') if d else '(缺)', d['bytes'] if d else 0))
    ev['byte_identical'] = all_ok
    ev['version'] = (io.open(os.path.join(BASE, 'VERSION'), encoding='utf-8').read().strip()
                     if os.path.exists(os.path.join(BASE, 'VERSION')) else '')
    ev['platform'] = sys.platform
    if '--json' in sys.argv:
        out = os.path.join(BASE, 'selfhost_evidence.json')
        with io.open(out, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(ev, f, ensure_ascii=False, indent=2, sort_keys=True)
            f.write('\n')
        print('证据文件：%s' % out)
    print('\n自举闭环：', '✅ 全部通过 —— B/C/D 三代产物逐字节一致（64 位工具链）'
          if all_ok else '❌ 存在失败')
    return 0 if all_ok else 1


if __name__ == '__main__':
    sys.exit(main())
