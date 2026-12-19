import ctypes, json, sys, os

DLL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "build", "imp_embed.dll")
d = ctypes.CDLL(DLL)
d.impor_inproc_new.restype = ctypes.c_void_p
d.impor_inproc_load_src.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p]
d.impor_inproc_load_src.restype = ctypes.c_int
d.impor_inproc_diag_count.argtypes = [ctypes.c_void_p]
d.impor_inproc_diag_count.restype = ctypes.c_int
d.impor_inproc_diag_json.argtypes = [ctypes.c_void_p]
d.impor_inproc_diag_json.restype = ctypes.c_char_p
d.impor_inproc_diag_text.argtypes = [ctypes.c_void_p, ctypes.c_int]
d.impor_inproc_diag_text.restype = ctypes.c_char_p
d.impor_inproc_error.argtypes = [ctypes.c_void_p]
d.impor_inproc_error.restype = ctypes.c_char_p
d.impor_inproc_free.argtypes = [ctypes.c_void_p]

BROKEN = b"""var a = 1
var  = 2
var c = 
print(add(1, 2))
def f():
    break
"""
GOOD = b"""var a = 1
print(a)
"""

vm = d.impor_inproc_new()
if not vm:
    sys.exit("new failed")

rc = d.impor_inproc_load_src(vm, BROKEN, len(BROKEN), b"broken.impor")
n = d.impor_inproc_diag_count(vm)
print("rc =", rc, " diag_count =", n)
print("error() =", d.impor_inproc_error(vm).decode("utf-8", "replace"))
for i in range(n):
    print("--- diag[%d] ---" % i)
    print(d.impor_inproc_diag_text(vm, i).decode("utf-8", "replace"))
j = d.impor_inproc_diag_json(vm).decode("utf-8", "replace")
obj = json.loads(j)
print("json ok: schema=%s count=%d items=%d" % (obj["schema"], obj["count"], len(obj["items"])))
for it in obj["items"]:
    print("   ", it["code"], "line", it["line"], "col", it["col"], "|", it["what"][:40])

rc2 = d.impor_inproc_load_src(vm, GOOD, len(GOOD), b"good.impor")
print("good: rc =", rc2, " diag_count =", d.impor_inproc_diag_count(vm),
      " json =", d.impor_inproc_diag_json(vm).decode("utf-8", "replace").strip())
d.impor_inproc_free(vm)
