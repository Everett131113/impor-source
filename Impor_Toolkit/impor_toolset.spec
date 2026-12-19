# -*- mode: python ; coding: utf-8 -*-
import os

ROOT = os.path.abspath(SPECPATH)

datas = [
    ('impor_paths.py', 'app'),
    ('launcher.py', 'app'),
    ('main_entry.py', 'app'),
    ('发布中心/release_center.py', 'app/发布中心'),
    ('项目工作台/impor_studio.py', 'app/项目工作台'),
    ('ImporOS图形前端/imporos_gui.py', 'app/ImporOS图形前端'),
    ('工具箱/toolbox.py', 'app/工具箱'),
    ('学堂/learn.py', 'app/学堂'),
    ('包商店与更新器/pkg_store.py', 'app/包商店与更新器'),
    ('_assets/impor-lang.ico', 'app/_assets'),
]

# 六个工具是作为数据文件放进包里的，PyInstaller 静态分析看不到它们 import 了什么，
# 所以这里把它们真正会用到的模块全部显式声明。
hiddenimports = [
    'tkinter',
    'tkinter.ttk',
    'tkinter.messagebox',
    'tkinter.filedialog',
    'tkinter.simpledialog',
    'tkinter.colorchooser',
    'tkinter.scrolledtext',
    'tkinter.font',
    'tkinter.constants',
    'tkinter.dialog',
    'tkinter.commondialog',
    'json',
    'queue',
    'subprocess',
    'threading',
    'tempfile',
    'glob',
    'shutil',
    'hashlib',
    'runpy',
    'traceback',
    'zipfile',
    'ctypes',
    'datetime',
    'random',
    'stat',
    'errno',
    'base64',
    'textwrap',
    'unicodedata',
    'collections',
    'functools',
    'itertools',
    'string',
    'binascii',
    'uuid',
    'copy',
    'math',
    'platform',
    'webbrowser',
    're',
]

a = Analysis(
    ['main_entry.py'],
    pathex=[ROOT],
    binaries=[],
    datas=datas,
    hiddenimports=hiddenimports,
    hookspath=[],
    hooksconfig={},
    runtime_hooks=[],
    excludes=[
        'numpy', 'pandas', 'matplotlib', 'scipy', 'PIL', 'Pillow',
        'PyQt5', 'PySide2', 'PySide6', 'wx', 'test', 'unittest',
        'distutils', 'setuptools', 'pip',
    ],
    noarchive=False,
    optimize=0,
)

pyz = PYZ(a.pure)

exe = EXE(
    pyz,
    a.scripts,
    a.binaries,
    a.datas,
    [],
    name='Impor工具集',
    debug=False,
    bootloader_ignore_signals=False,
    strip=False,
    upx=False,
    runtime_tmpdir=None,
    console=False,
    disable_windowed_traceback=False,
    argv_emulation=False,
    target_arch=None,
    codesign_identity=None,
    entitlements_file=None,
    icon=os.path.join(ROOT, '_assets', 'impor-lang.ico'),
)
