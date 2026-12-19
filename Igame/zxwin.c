/* zxwin.c —— 绕开 Impor FFI 参数上限的垫片（64 位）
   实测：动态 ffi_call 上限 6 个参数，且跨语言传指针容易丢高位。
   所以这里统一用「一块 long long 数组 + 单指针参数」的接口：
       Impor 侧用 ffi_write_i64 把参数写进数组，然后只传一个 ptr 进来。
   已包：CreateWindowExA(12) / CreateFontA(14) / BitBlt(9) / TransparentBlt(11) / SetWindowPos(7)
   编译：x86_64-win32-tcc.exe -shared -o zxwin64.dll zxwin.c */
#include <windows.h>
#include <stdio.h>

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
int WINAPI MultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, WCHAR *w, int wn);

typedef BOOL (WINAPI *PFN_TBLT)(HDC, int, int, int, int, HDC, int, int, int, int, UINT);

static PFN_TBLT g_tblt = 0;

/* 诊断：把收到的参数写进 zx_dbg.txt */
static void zx_log(const long long *a, const char *cls, const char *title, long long hw)
{
    FILE *fp = fopen("zx_dbg.txt", "a");
    if (!fp) return;
    fprintf(fp, "cls=[%s] title=[%s] hw=%lld\n", cls, title, hw);
    if (a)
        fprintf(fp, "  a0=%lld a1=%lld a2=%lld a3=%lld a4=%lld a5=%lld a6=%lld a7=%lld a8=%lld a9=%lld\n",
                a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
    fclose(fp);
}

static void zx_log2(const char *tag, const char *s, long long v)
{
    FILE *fp = fopen("zx_dbg.txt", "a");
    if (!fp) return;
    fprintf(fp, "%s [%s] %lld\n", tag, s ? s : "", v);
    fclose(fp);
}

/* 建窗一条龙：Impor 只传 客户区宽、高、标题，其余全在 C 里算。
   这样完全避开「跨语言拼 RECT / 传 12 个参数」的坑。 */
__declspec(dllexport) long long zx_open(long long w, long long h, const char *title)
{
    HINSTANCE hinst = GetModuleHandleA(0);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    RECT r;
    WCHAR wt[512];
    HWND hw;
    int ww, wh;

    r.left = 0;
    r.top = 0;
    r.right = (LONG)w;
    r.bottom = (LONG)h;
    AdjustWindowRectEx(&r, style, 0, 0);
    ww = r.right - r.left;
    wh = r.bottom - r.top;
    if (ww < (int)w) ww = (int)w;
    if (wh < (int)h) wh = (int)h;

    MultiByteToWideChar(CP_UTF8, 0, title ? title : "Igame", -1, wt, 512);
    hw = CreateWindowExW(0, L"STATIC", wt, style, 40, 30, ww, wh, 0, 0, hinst, 0);
    zx_log2("zx_open", title, (long long)hw);
    if (!hw) return 0;
    ShowWindow(hw, SW_SHOW);
    UpdateWindow(hw);
    return (long long)hw;
}

/* 客户区改尺寸（DPI 缩放用）：同样是 Impor 只给宽高 */
__declspec(dllexport) long long zx_resize(long long hwnd, long long w, long long h)
{
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    RECT r;
    r.left = 0;
    r.top = 0;
    r.right = (LONG)w;
    r.bottom = (LONG)h;
    AdjustWindowRectEx(&r, style, 0, 0);
    return (long long)SetWindowPos((HWND)hwnd, 0, 0, 0, r.right - r.left, r.bottom - r.top,
                                  SWP_NOMOVE | SWP_NOZORDER);
}

/* 建窗：数值走数组，两个字符串指针仍由 ffi_call 的 ptr 直接传（token 才会被转成真地址） */
__declspec(dllexport) long long zx_make3(const long long *a, const char *cls, const char *title)
{
    HWND h = CreateWindowExA(
        (DWORD)a[0], cls, title, (DWORD)a[1],
        (int)a[2], (int)a[3], (int)a[4], (int)a[5],
        (HWND)a[6], (HMENU)a[7], (HINSTANCE)a[8], (LPVOID)a[9]);
    zx_log(a, cls, title, (long long)h);
    return (long long)h;
}

/* 建字体：前 13 个数值走数组，字体名指针单独传 */
__declspec(dllexport) long long zx_font3(const long long *a, const char *face)
{
    return (long long)CreateFontA(
        (int)a[0], (int)a[1], (int)a[2], (int)a[3], (int)a[4], (int)a[5], (int)a[6],
        (int)a[7], (int)a[8], (int)a[9], (int)a[10], (int)a[11], (int)a[12], face);
}

/* 槽位 0..8：BitBlt(dst, x, y, w, h, src, sx, sy, rop) */
__declspec(dllexport) long long zx_blt2(const long long *a)
{
    return (long long)BitBlt((HDC)a[0], (int)a[1], (int)a[2], (int)a[3],
                             (int)a[4], (HDC)a[5], (int)a[6], (int)a[7], (DWORD)a[8]);
}

/* 槽位 0..10：TransparentBlt */
__declspec(dllexport) long long zx_tblt2(const long long *a)
{
    if (!g_tblt)
    {
        HMODULE m = LoadLibraryA("msimg32.dll");
        if (m) g_tblt = (PFN_TBLT)GetProcAddress(m, "TransparentBlt");
    }
    if (!g_tblt) return 0;
    return (long long)g_tblt((HDC)a[0], (int)a[1], (int)a[2], (int)a[3], (int)a[4],
                             (HDC)a[5], (int)a[6], (int)a[7], (int)a[8], (int)a[9],
                             (UINT)a[10]);
}

/* 鼠标查询：idx 0=客户区x 1=客户区y 2=左键是否按下
   在 C 里读，避开 Impor FFI 返回值高位不确定的问题 */
__declspec(dllexport) long long zx_mouse(long long hwnd, long long idx)
{
    POINT p;
    if (idx == 2)
        return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? 1 : 0;
    GetCursorPos(&p);
    if (hwnd) ScreenToClient((HWND)hwnd, &p);
    if (idx == 1) return (long long)p.y;
    return (long long)p.x;
}

/* 槽位 0..6：SetWindowPos(hwnd, after, x, y, cx, cy, flags) */
__declspec(dllexport) long long zx_spos2(const long long *a)
{
    long long v = a[1];
    HWND after;
    if (v == -1 || v == 4294967295LL)
        after = HWND_TOPMOST;
    else
        after = (HWND)v;
    return (long long)SetWindowPos((HWND)a[0], after, (int)a[2], (int)a[3],
                                   (int)a[4], (int)a[5], (UINT)a[6]);
}