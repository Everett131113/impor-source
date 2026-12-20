"""test_embed_err.py —— 嵌入层「失败的机器可读出口」冒烟（2026-12-19）

验证 impor_inproc_error_code / impor_inproc_error_json：
  1) 编译失败 → stage=compile，code 是码表里的码
  2) 运行期除零 → stage=runtime，code=E1001
  3) 正常脚本 → count=0（不是空串，宿主据此知道「没坏」）
用法：python imporc_core\\test_embed_err.py
"""
import ctypes, json, os, sys

dll = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'build', 'imp_embed.dll')
lib = ctypes.CDLL(dll)

lib.impor_inproc_new.restype = ctypes.c_void_p
lib.impor_inproc_free.argtypes = [ctypes.c_void_p]
lib.impor_inproc_load_src.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p]
lib.impor_inproc_run.argtypes = [ctypes.c_void_p]
for fn in ('impor_inproc_error', 'impor_inproc_error_code', 'impor_inproc_error_json'):
    getattr(lib, fn).argtypes = [ctypes.c_void_p]
    getattr(lib, fn).restype = ctypes.c_char_p

fails = []

def load_run(src):
    vm = lib.impor_inproc_new()
    rc = lib.impor_inproc_load_src(vm, src.encode(), len(src.encode()), b't.impor')
    run = lib.impor_inproc_run(vm) if rc == 0 else None
    out = {
        'rc': rc,
        'run': run,
        'code': lib.impor_inproc_error_code(vm).decode(),
        'json': lib.impor_inproc_error_json(vm).decode(),
    }
    lib.impor_inproc_free(vm)
    return out

# 1) 编译失败
r = load_run('var  = 1\n')
j = json.loads(r['json'])
print('compile :', r['rc'], r['code'], j['stage'], j['line'])
if j['stage'] != 'compile' or not r['code'].startswith('E'):
    fails.append('编译失败没有给出 compile 阶段/错误码')
if not j['fix'] or not j['doc']:
    fails.append('编译失败的 JSON 缺少 fix/doc')

# 2) 运行期除零
r = load_run('print(1 / 0)\n')
j = json.loads(r['json'])
print('runtime :', r['run'], r['code'], j['stage'], j['line'], j['exc'])
if j['stage'] != 'runtime' or r['code'] != 'E1001':
    fails.append('运行期除零没有给出 runtime / E1001')

# 3) 正常脚本
r = load_run('print(1)\n')
j = json.loads(r['json'])
print('clean   :', r['rc'], r['run'], j['count'], repr(r['code']))
if j['count'] != 0 or r['code'] != '':
    fails.append('干净脚本不该报错')

# 4) JSON 必须能解析（转义正确）
for src in ['print(1 / 0)\n', 'var a = "x\'y\\"z"\nvar  = 2\n']:
    r = load_run(src)
    try:
        json.loads(r['json'])
    except Exception as e:
        fails.append('JSON 不是合法 JSON：%s (%r)' % (e, r['json'][:120]))

if fails:
    print('\nFAIL')
    for f in fails:
        print('  -', f)
    sys.exit(1)
print('\nOK：编译期/运行期/干净三种情况都对，JSON 合法')
