# -*- mode: python ; coding: utf-8 -*-
"""Impor CLI 的「免解包」目录版。

与 ImporPortable.spec 完全同源，唯一区别是产出 onedir：
不再每次启动都往 %TEMP% 解压 13.8 MB，启动从 5~9 s 降到 1 s 内。

构建：python -m PyInstaller --noconfirm ImporFast.spec
产物：dist_fast\\ImporFast\\ImporFast.exe
"""
a = Analysis(
    ['portable_entry.py'],
    pathex=[],
    binaries=[],
    datas=[
        ('VERSION', '.'),
        ('impor/c_runtime.c', 'impor'),
        ('impor/fastvm.c', 'impor'),
        ('impor/std', 'impor/std'),
        ('impor/tcc', 'impor/tcc'),
        ('impor/assets/icons/impor.ico', 'impor/assets/icons'),
        ('impor-lang.ico', '.'),
    ],
    hiddenimports=['impor.nvm', 'impor.optc', 'impor.x64asm',
                   'impor.pe64', 'impor.native64', 'impor.elf64',
                   'impor.heap_rt', 'impor.builtin_rt',
                   'impor.dtoa_rt', 'impor.atod_rt',
                   'impor.irop', 'impor.ssa', 'impor.fastvm', 'impor.fastnat'],
    hookspath=[],
    hooksconfig={},
    runtime_hooks=[],
    excludes=['pytest', 'numpy', 'PIL'],
    noarchive=False,
    optimize=0,
)
pyz = PYZ(a.pure)
exe = EXE(
    pyz,
    a.scripts,
    [],
    exclude_binaries=True,
    name='ImporFast',
    debug=False,
    bootloader_ignore_signals=False,
    strip=False,
    upx=False,
    console=True,
    disable_windowed_traceback=False,
    argv_emulation=False,
    target_arch=None,
    codesign_identity=None,
    entitlements_file=None,
    icon=['impor-lang.ico'],
)
coll = COLLECT(
    exe,
    a.binaries,
    a.datas,
    strip=False,
    upx=False,
    name='ImporFast',
)