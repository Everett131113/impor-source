# -*- coding: utf-8 -*-
"""IDLE 模式：在 Impor Studio 里一键切成 IDLE 那种「提示符 + 编辑窗」的形态。

为什么放在 IDE 里而不是再发一个 exe：
  * 用户已经有 Studio，多一个入口就多一份要同步的代码；
  * IDLE 模式要用的解释器、诊断渲染、主题、多标签，Studio 里全都现成。

进入 IDLE 模式做的事只有两件：
  1) 把活动栏 / 资源管理器 / 大纲从 paned 里摘掉（底部输出面板也让位），
     只留编辑区，视觉上就是 IDLE 的编辑窗；
  2) 在编辑区下方插一条 Impor Shell，提示符 impor>，回车执行、
     块体自动续行缩进、报错是语言自己的四段式。

退出时按原顺序把三个面板装回去，不改变用户原来的布局习惯。
"""
from __future__ import annotations

import os
import queue
import re
import threading
import time
import tkinter as tk
from tkinter import ttk

try:
    from .lexer import BUILTIN_NAMES, KEYWORDS
except Exception:  # 极端情况下退回「不高亮」，不影响执行
    KEYWORDS, BUILTIN_NAMES = set(), set()

TOKEN_RE = re.compile(
    r'(?P<str>"(?:[^"\\\n]|\\.)*"?|\'(?:[^\'\\\n]|\\.)*\'?)'
    r"|(?P<com>//[^\n]*|##[^\n]*)"
    r"|(?P<num>\b\d+(?:\.\d+)?\b)"
    r"|(?P<name>[A-Za-z_][A-Za-z0-9_]*)"
)

HL_TAGS = ("ikw", "ihead", "istr", "inum", "icom", "ibuiltin")

HISTORY_PATH = os.path.join(os.path.expanduser("~"), ".impor_idle_history.json")

INDENT = 4
PROMPT = "impor> "
CONT = "    ...> "

BLOCK_HEADS = {
    "if", "elseif", "else", "while", "for", "def", "func", "fn", "class",
    "try", "catch", "finally", "switch", "case", "default", "until", "with",
    "repeat", "loop",
}

IDLE_HELP = """Impor Shell -- IDLE mode

  help            this text
  vars            names you defined (built-ins hidden)
  clear           clear the shell
  restart         new interpreter
  exit            leave IDLE mode

Blocks are indentation only, no colon:
  if x > 0
      print(x)
"""


def _split_indent(line: str) -> int:
    n = 0
    for ch in line:
        if ch == " ":
            n += 1
        elif ch == "\t":
            n += INDENT
        else:
            break
    return n


def _needs_more(text: str) -> bool:
    lines = [ln for ln in text.splitlines() if ln.strip()]
    if not lines:
        return False
    last = lines[-1]
    s = last.strip()
    if s.endswith(":") or s.endswith("\\"):
        return True
    if last[:1] in (" ", "\t"):
        return True
    return s.split(None, 1)[0] in BLOCK_HEADS


class IdleModeMixin:
    """混入 App：提供 toggle_idle_mode 以及内嵌的 Impor Shell。"""

    idle_mode = False

    # ---------------- 开关 ----------------
    def toggle_idle_mode(self, force=None):
        want = (not self.idle_mode) if force is None else bool(force)
        if want == self.idle_mode:
            return
        self.idle_mode = want
        try:
            if want:
                self._idle_enter()
            else:
                self._idle_exit()
        except Exception as exc:  # 切布局失败也要让用户知道，不静默
            self.idle_mode = not want
            try:
                self.toast("IDLE 模式切换失败：%s" % exc, "err")
            except Exception:
                pass
            return
        try:
            self.toast("IDLE 模式：开（Shell 在下方，F5 直接把当前文件跑进 Shell）"
                       if want else "IDLE 模式：关")
        except Exception:
            pass

    def _idle_enter(self):
        self._idle_hidden = []
        current = set(str(p) for p in self.paned.panes())
        for w, opts in ((self.activity, dict(minsize=46, width=46)),
                        (self.sidebar_ref, dict(minsize=150, width=210)),
                        (self.outline_panel, dict(minsize=150, width=190))):
            try:
                if str(w) in current:
                    self.paned.forget(w)
                    self._idle_hidden.append((w, opts))
            except Exception:
                pass
        try:
            bottom = getattr(self, "bottom", None)
            if bottom is not None and str(bottom) in set(str(p) for p in self.center.panes()):
                self.center.forget(bottom)
                self._idle_bottom_hidden = True
        except Exception:
            pass
        self._idle_build()
        try:
            height = int((getattr(self, "cfg", {}) or {}).get("idle_shell_h") or 300)
        except Exception:
            height = 300
        try:
            self.center.add(self.idle_shell, height=max(160, height))
        except Exception:
            pass
        self.idle_focus()

    def _idle_exit(self):
        # 记住用户自己拖出来的高度，下次进来还是这个大小
        try:
            h = int(self.center.panecget(self.idle_shell, "height") or 0)
            if h > 0 and getattr(self, "cfg", None) is not None:
                self.cfg["idle_shell_h"] = h
        except Exception:
            pass
        try:
            self._idle_hide_complete()
            self._idle_save_history()
        except Exception:
            pass
        try:
            self.center.forget(self.idle_shell)
        except Exception:
            pass
        for w, opts in getattr(self, "_idle_hidden", []):
            try:
                if w is self.activity:
                    self.paned.add(w, before=self.center, **opts)
                elif w is self.sidebar_ref:
                    self.paned.add(w, before=self.center, **opts)
                else:
                    self.paned.add(w, after=self.center, **opts)
            except Exception:
                pass
        if getattr(self, "_idle_bottom_hidden", False):
            try:
                self.center.add(getattr(self, "bottom"), height=200)
            except Exception:
                pass
            self._idle_bottom_hidden = False
        try:
            self.focus_editor()
        except Exception:
            pass

    # ---------------- 面板 ----------------
    def _idle_build(self):
        from .editor_theme import THEME

        if getattr(self, "idle_shell", None) is not None:
            self.idle_restyle()
            return

        mono = getattr(self, "mono", "Consolas")
        size = int(getattr(self, "font_size", 11))
        ui = ("Microsoft YaHei UI", 8)

        self.idle_shell = tk.Frame(self.center, bg=THEME["panel"])
        head = tk.Frame(self.idle_shell, bg=THEME["panel_head"], height=32)
        head.pack(fill=tk.X)
        head.pack_propagate(False)
        self.idle_head = head
        # 体量标记：一个小色块 + 名字，和底部其他面板区分开
        self.idle_dot = tk.Frame(head, bg=THEME["accent"], width=3, height=12)
        self.idle_dot.pack(side=tk.LEFT, padx=(12, 8))
        self.idle_title = tk.Label(head, text="Impor Shell", bg=THEME["panel_head"],
                                   fg=THEME["fg_bright"], font=(mono, max(8, size - 3), "bold"))
        self.idle_title.pack(side=tk.LEFT)

        # 先 pack 右侧按钮：窗口窄时被挤掉的应该是提示文字，不是能点的按钮
        self.idle_buttons = []
        for text, cmd in (("关闭 IDLE", lambda: self.toggle_idle_mode(False)),
                          ("清空", self.idle_clear),
                          ("重启", self.idle_restart)):
            lbl = tk.Label(head, text=text, bg=THEME["panel_head"], fg=THEME["muted"],
                           font=ui, cursor="hand2", padx=8)
            lbl.pack(side=tk.RIGHT, padx=(0, 6))
            lbl.bind("<Button-1>", lambda e, c=cmd: (c(), "break")[1])
            lbl.bind("<Enter>", lambda e, w=lbl: w.configure(fg=THEME["fg_bright"]))
            lbl.bind("<Leave>", lambda e, w=lbl: w.configure(fg=THEME["muted"]))
            self.idle_buttons.append(lbl)

        self.idle_state = tk.Label(head, text="\u25cf ready", bg=THEME["panel_head"],
                                   fg=THEME["muted"], font=ui)
        self.idle_state.pack(side=tk.RIGHT, padx=(0, 12))
        self.idle_hint = tk.Label(head, text="blocks: no colon  \u00b7  F5 runs here",
                                  bg=THEME["panel_head"], fg=THEME["muted"], font=ui)
        self.idle_hint.pack(side=tk.LEFT, padx=(10, 10))

        tk.Frame(self.idle_shell, bg=THEME["border"], height=1).pack(fill=tk.X)

        body = tk.Frame(self.idle_shell, bg=THEME["editor"])
        body.pack(fill=tk.BOTH, expand=True)
        # 左侧 2px 强调边，让 Shell 有自己的形，不是一块随便的文本框
        self.idle_edge = tk.Frame(body, bg=THEME["accent"], width=2)
        self.idle_edge.pack(side=tk.LEFT, fill=tk.Y)
        self.idle_text = tk.Text(
            body, wrap="word", bd=0, highlightthickness=0, undo=False,
            padx=14, pady=10, insertwidth=2, font=(mono, size),
            spacing1=1, spacing3=1, bg=THEME["editor"], fg=THEME["fg"],
            insertbackground=THEME["accent"], selectbackground=THEME["selection"],
            selectforeground=THEME["fg_bright"],
        )
        sb = ttk.Scrollbar(body, orient="vertical", command=self.idle_text.yview)
        self.idle_text.configure(yscrollcommand=sb.set)
        sb.pack(side=tk.RIGHT, fill=tk.Y)
        self.idle_text.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.idle_scroll = sb
        try:
            self._idle_build_styles()
        except Exception:
            pass

        self._idle_q = queue.Queue()
        self._idle_buffer = ""
        self._idle_history = self._idle_load_history()
        self._idle_hist_pos = len(self._idle_history)
        self._idle_busy = False
        self._idle_plen = 0
        self._idle_tail = False
        self._idle_interp = None
        self._idle_popup = None
        self._idle_popup_box = None
        self._idle_comp_job = None
        self._idle_jump_target = None

        t = self.idle_text
        t.bind("<Return>", self._idle_on_return)
        t.bind("<Key>", self._idle_on_key)
        t.bind("<KeyRelease>", self._idle_on_release)
        t.bind("<Tab>", self._idle_tab)
        t.bind("<Control-l>", lambda e: (self.idle_clear(), "break")[1])
        t.bind("<<Paste>>", self._idle_on_paste)
        t.bind("<Button-1>", lambda e: (t.after(1, self._idle_clamp), None)[1])
        t.bind("<Button-3>", self._idle_menu)
        t.bind("<FocusOut>", lambda e: self._idle_hide_complete())
        try:
            t.tag_bind("jump", "<Button-1>", self._idle_jump_to)
        except Exception:
            pass
        for seq in ("<F5>", "<F1>", "<F2>", "<F6>", "<F8>", "<F9>", "<F10>",
                    "<F11>", "<F12>", "<Shift-F8>", "<Alt-F12>", "<Alt-Left>",
                    "<Alt-Right>", "<Alt-Up>", "<Alt-Down>", "<Control-Return>",
                    "<Control-b>", "<Control-k>", "<Control-g>"):
            t.bind(seq, lambda e: "break")

        self.idle_interp_new()
        self._idle_banner()
        self._idle_pump()

    def _idle_build_styles(self):
        from .editor_theme import THEME

        mono = getattr(self, "mono", "Consolas")
        size = int(getattr(self, "font_size", 11))
        t = self.idle_text
        t.tag_configure("prompt", foreground=THEME["accent"],
                        font=(mono, size, "bold"))
        t.tag_configure("out", foreground=THEME["fg"])
        t.tag_configure("err", foreground=THEME["red"])
        t.tag_configure("ok", foreground=THEME["green"])
        t.tag_configure("note", foreground=THEME["muted"])
        t.tag_configure("rule", foreground=THEME["border"])
        # 输入行的实时语法高亮（和编辑器同一套色，keyword / 块头 / 字符串 / 数字 / 注释 / 内置）
        t.tag_configure("ikw", foreground=THEME["orange"])
        t.tag_configure("ihead", foreground=THEME["yellow"])
        t.tag_configure("istr", foreground=THEME["green"])
        t.tag_configure("inum", foreground=THEME["cyan"])
        t.tag_configure("icom", foreground=THEME["comment"],
                        font=(mono, size, "italic"))
        t.tag_configure("ibuiltin", foreground=THEME["sem_field"])
        # 输入行底纹：比正文弱一档，只看得出「光标这一行在哪」
        t.tag_configure("inputline", background=THEME["curline"])
        # 报错下方的跳转行：可点击回到编辑器对应行
        t.tag_configure("jump", foreground=THEME["accent"], underline=True)

    def idle_restyle(self):
        """主题切换后重新上色（IDLE 面板跟着 IDE 走）。"""
        from .editor_theme import THEME

        if getattr(self, "idle_shell", None) is None:
            return
        try:
            self.idle_shell.configure(bg=THEME["panel"])
            self.idle_head.configure(bg=THEME["panel_head"])
            self.idle_dot.configure(bg=THEME["accent"])
            self.idle_edge.configure(bg=THEME["accent"])
            self.idle_title.configure(bg=THEME["panel_head"], fg=THEME["fg_bright"])
            self.idle_hint.configure(bg=THEME["panel_head"], fg=THEME["muted"])
            self.idle_state.configure(bg=THEME["panel_head"])
            for lbl in self.idle_buttons:
                lbl.configure(bg=THEME["panel_head"])
            self.idle_text.configure(
                bg=THEME["editor"], fg=THEME["fg"],
                insertbackground=THEME["accent"],
                selectbackground=THEME["selection"],
                selectforeground=THEME["fg_bright"],
            )
            self._idle_build_styles()
        except Exception:
            pass

    # ---------------- Shell 基础 ----------------
    def idle_interp_new(self):
        from .interpreter import Interpreter

        self._idle_interp = Interpreter(
            log_cb=lambda s: self._idle_q.put(("out", s + "\n")),
            gui_root=self.root,
        )

    def _idle_write(self, s, tag="out"):
        try:
            self.idle_text.insert("end-1c", s, tag)
            self.idle_text.see("end")
        except Exception:
            pass

    def _idle_banner(self):
        from . import __version__

        self._idle_write("Impor (I++) %s" % __version__, "prompt")
        self._idle_write("  \u00b7  IDLE mode  \u00b7  help for commands\n", "note")
        self._idle_write("blocks end by dedent \u2014 no colon after if / while / def\n\n", "note")
        self._idle_prompt()

    def _idle_prompt(self, cont=False, indent=0):
        head = CONT if cont else PROMPT
        self._idle_write(head, "prompt")
        self._idle_plen = len(head)
        self._idle_tail = True
        t = self.idle_text
        t.mark_set("idle_input", "end-1c")
        t.mark_gravity("idle_input", "left")
        if indent:
            self._idle_write(" " * indent, "prompt")
        t.mark_set("insert", "end-1c")
        t.see("end")
        self._idle_band()
        self._idle_colorize()
        self._idle_state_ready()

    def _idle_band(self):
        """给正在输入的那一行铺一条浅色底，像 IDLE 的输入行也有个落点。"""
        t = self.idle_text
        try:
            t.tag_remove("inputline", "1.0", "end")
            t.tag_add("inputline", "idle_input linestart", "idle_input lineend+1c")
            t.tag_lower("inputline")
        except Exception:
            pass

    # ---- 输入行实时高亮（和编辑器同一套配色）----
    def _idle_schedule_color(self, _ev=None):
        t = self.idle_text
        if getattr(self, "_idle_color_job", None) is not None:
            try:
                t.after_cancel(self._idle_color_job)
            except Exception:
                pass
        try:
            self._idle_color_job = t.after(35, self._idle_colorize)
        except Exception:
            self._idle_color_job = None

    def _idle_colorize(self, _ev=None):
        self._idle_color_job = None
        t = self.idle_text
        try:
            first = t.index("idle_input linestart")
        except Exception:
            return
        for tag in HL_TAGS:
            try:
                t.tag_remove(tag, first, "end")
            except Exception:
                return
        try:
            seg = t.get(first, "end-1c")
        except Exception:
            return
        if not seg:
            return
        base = int(first.split(".")[0])
        for i, line in enumerate(seg.split("\n")):
            if not line:
                continue
            ln = base + i
            for m in TOKEN_RE.finditer(line):
                kind = m.lastgroup
                if kind == "name":
                    word = m.group()
                    if word in BLOCK_HEADS:
                        tag = "ihead"
                    elif word in KEYWORDS:
                        tag = "ikw"
                    elif word in BUILTIN_NAMES:
                        tag = "ibuiltin"
                    else:
                        continue
                else:
                    tag = {"str": "istr", "com": "icom", "num": "inum"}[kind]
                try:
                    t.tag_add(tag, "%d.%d" % (ln, m.start()), "%d.%d" % (ln, m.end()))
                except Exception:
                    pass

    def _idle_set_state(self, text, color):
        try:
            self.idle_state.configure(text="\u25cf " + text, fg=color)
        except Exception:
            pass

    # ---- 自动补全（关键词 + 内置 + 你自己定义的变量/函数）----
    def _idle_prefix(self):
        try:
            before = self.idle_text.get("idle_input", "insert")
        except Exception:
            return ""
        m = re.search(r"[A-Za-z_][A-Za-z0-9_]*$", before)
        return m.group() if m else ""

    def _idle_candidates(self, prefix):
        names = set()
        try:
            names.update(KEYWORDS)
            names.update(BUILTIN_NAMES)
        except Exception:
            pass
        try:
            if self._idle_interp is not None:
                names.update(self._idle_interp.global_env.store.keys())
        except Exception:
            pass
        low = prefix.lower()
        hits = [n for n in names
                if n.lower().startswith(low) and n != prefix and not n.startswith("_")]
        hits.sort(key=lambda s: (len(s), s.lower()))
        return hits[:8]

    def _idle_show_complete(self):
        # 焦点不在这条 Shell 上就不弹，免得弹窗飘在别的窗口前面
        try:
            if self.idle_text.focus_get() is not self.idle_text:
                self._idle_hide_complete()
                return
        except Exception:
            pass
        prefix = self._idle_prefix()
        if not prefix:
            self._idle_hide_complete()
            return
        hits = self._idle_candidates(prefix)
        if not hits:
            self._idle_hide_complete()
            return
        # 拿不到光标坐标就干脆不显示，不要飞到屏幕角落
        try:
            bbox = self.idle_text.bbox("insert")
        except Exception:
            bbox = None
        if not bbox:
            self._idle_hide_complete()
            return
        from .editor_theme import THEME

        self._idle_prefix_word = prefix
        pop = getattr(self, "_idle_popup", None)
        if pop is None:
            pop = tk.Toplevel(self.root)
            pop.wm_overrideredirect(True)
            pop.attributes("-topmost", True)
            box = tk.Listbox(
                pop, bd=0, highlightthickness=1, activestyle="none",
                exportselection=False, takefocus=0,
                bg=THEME["panel"], fg=THEME["fg"],
                selectbackground=THEME["accent_soft"],
                selectforeground=THEME["fg_bright"],
                highlightbackground=THEME["border"], highlightcolor=THEME["accent"],
                font=(getattr(self, "mono", "Consolas"), max(8, int(getattr(self, "font_size", 11)) - 2)),
            )
            box.pack(fill=tk.BOTH, expand=True)
            self._idle_popup = pop
            self._idle_popup_box = box
            box.bind("<Button-1>", lambda e: (self._idle_accept(), "break")[1])
        box = self._idle_popup_box
        box.delete(0, "end")
        for name in hits:
            box.insert("end", "  " + name)
        box.selection_clear(0, "end")
        box.selection_set(0)
        box.configure(height=len(hits))

        try:
            x, y, w, h = bbox
            pop.update_idletasks()
            pw = max(box.winfo_reqwidth(), 96)
            ph = max(box.winfo_reqheight(), 24)
            px = self.idle_text.winfo_rootx() + x
            py = self.idle_text.winfo_rooty() + y + h + 2
            if py + ph > self.idle_text.winfo_screenheight():
                py = max(0, self.idle_text.winfo_rooty() + y - ph - 2)
            pop.geometry("%dx%d+%d+%d" % (pw, ph, px, py))
        except Exception:
            pass
        pop.deiconify()
        pop.lift()

    def _idle_hide_complete(self):
        pop = getattr(self, "_idle_popup", None)
        if pop is not None:
            try:
                pop.withdraw()
            except Exception:
                pass

    def _idle_move_complete(self, step):
        box = getattr(self, "_idle_popup_box", None)
        pop = getattr(self, "_idle_popup", None)
        if box is None or pop is None or not pop.winfo_viewable():
            return False
        n = box.size()
        if n <= 0:
            return False
        cur = box.curselection()
        idx = (cur[0] if cur else 0) + step
        idx = max(0, min(n - 1, idx))
        box.selection_clear(0, "end")
        box.selection_set(idx)
        box.see(idx)
        return True

    def _idle_accept(self):
        box = getattr(self, "_idle_popup_box", None)
        pop = getattr(self, "_idle_popup", None)
        if box is None or pop is None or not pop.winfo_viewable():
            return False
        cur = box.curselection()
        if not cur:
            return False
        word = box.get(cur[0]).strip()
        prefix = getattr(self, "_idle_prefix_word", "")
        t = self.idle_text
        try:
            t.delete("insert - %dc" % len(prefix), "insert")
            t.insert("insert", word)
        except Exception:
            return False
        self._idle_hide_complete()
        self._idle_band()
        self._idle_colorize()
        return True


    def _idle_state_ready(self):
        from .editor_theme import THEME

        self._idle_set_state("ready", THEME["muted_dim"])

    def _idle_state_busy(self):
        from .editor_theme import THEME

        self._idle_set_state("running\u2026", THEME["orange"])

    def _idle_state_error(self):
        from .editor_theme import THEME

        self._idle_set_state("error", THEME["red"])

    def _idle_drop_prompt(self):
        if not self._idle_tail:
            return
        t = self.idle_text
        try:
            start = t.index("idle_input - %dc" % self._idle_plen)
            t.delete(start, "end-1c")
        except Exception:
            pass
        self._idle_tail = False
        try:
            t.tag_remove("inputline", "1.0", "end")
            t.mark_set("idle_input", "end-1c")
            t.mark_gravity("idle_input", "left")
            if t.get("insert linestart", "insert").strip():
                t.insert("end-1c", "\n")
        except Exception:
            pass

    def idle_clear(self):
        self._idle_hide_complete()
        if self._idle_busy:
            return
        self.idle_text.delete("1.0", "end")
        self._idle_tail = False
        self._idle_prompt()

    def idle_restart(self):
        if self._idle_busy:
            return
        self.idle_interp_new()
        self._idle_write("-- interpreter restarted --\n", "note")
        self._idle_prompt()

    def idle_focus(self):
        try:
            self.idle_text.focus_set()
            self.idle_text.mark_set("insert", "end-1c")
        except Exception:
            pass

    def idle_refresh_font(self):
        """Shell 的字号必须跟编辑器一致（改字号 / 缩放时调用）。"""
        if getattr(self, "idle_shell", None) is None:
            return
        mono = getattr(self, "mono", "Consolas")
        size = int(getattr(self, "font_size", 11))
        try:
            self.idle_text.configure(font=(mono, size))
            self.idle_title.configure(font=(mono, max(8, size - 3), "bold"))
            self.idle_hint.configure(font=("Microsoft YaHei UI", max(8, min(10, size - 3))))
            for lbl in self.idle_buttons:
                lbl.configure(font=("Microsoft YaHei UI", max(8, min(10, size - 3))))
            self._idle_build_styles()
            self._idle_band()
            self._idle_colorize()
        except Exception:
            pass

    # ---------------- 键盘 ----------------
    def _idle_clamp(self):
        try:
            t = self.idle_text
            if t.compare("insert", "<", "idle_input"):
                t.mark_set("insert", "end-1c")
        except Exception:
            pass

    def _idle_on_key(self, ev):
        pop = getattr(self, "_idle_popup", None)
        if pop is not None:
            try:
                visible = pop.winfo_viewable()
            except Exception:
                visible = False
            if visible:
                if ev.keysym in ("Up", "Down"):
                    self._idle_move_complete(-1 if ev.keysym == "Up" else 1)
                    return "break"
                if ev.keysym == "Tab":
                    if self._idle_accept():
                        return "break"
                if ev.keysym == "Escape":
                    self._idle_hide_complete()
                    return "break"
        if ev.state & 0x4:
            if ev.keysym.lower() in ("c", "a", "v", "x"):
                return None
            return "break"
        if ev.keysym in ("Left", "Home"):
            try:
                if self.idle_text.compare("insert", "<=", "idle_input"):
                    return "break"
            except Exception:
                pass
            return None
        if ev.keysym == "Up":
            self._idle_history(-1)
            return "break"
        if ev.keysym == "Down":
            self._idle_history(1)
            return "break"
        if ev.keysym in ("BackSpace", "Delete"):
            try:
                if self.idle_text.compare("insert", "<=", "idle_input"):
                    return "break"
            except Exception:
                pass
            return None
        if ev.keysym in ("Shift_L", "Shift_R", "Control_L", "Control_R", "Alt_L",
                         "Alt_R", "Caps_Lock", "Escape", "Tab", "Right", "End",
                         "Prior", "Next", "F1", "F5", "F6", "F7", "F8", "F9",
                         "F10", "F11", "F12", "Super_L", "Insert"):
            return None
        if self._idle_busy:
            self.root.bell()
            return "break"
        if ev.char and ev.char >= " ":
            self._idle_clamp()
        return None

    def _idle_tab(self, _ev):
        """Shell 里 Tab 补 4 格缩进，不跑去切控件焦点。"""
        if self._idle_busy:
            return "break"
        self._idle_clamp()
        self.idle_text.insert("insert", " " * INDENT)
        self._idle_band()
        return "break"

    def _idle_menu(self, ev):
        from .editor_theme import THEME

        t = self.idle_text
        menu = tk.Menu(t, tearoff=0, bg=THEME["panel"], fg=THEME["fg"],
                       activebackground=THEME["accent_soft"],
                       activeforeground=THEME["fg_bright"])
        menu.add_command(label="复制", command=lambda: t.event_generate("<<Copy>>"))
        menu.add_command(label="粘贴", command=lambda: self._idle_on_paste(None))
        menu.add_command(label="全选", command=lambda: t.tag_add("sel", "1.0", "end-1c"))
        menu.add_separator()
        menu.add_command(label="清空 Shell  (Ctrl+L)", command=self.idle_clear)
        menu.add_command(label="重启解释器", command=self.idle_restart)
        menu.add_separator()
        menu.add_command(label="关闭 IDLE 模式", command=lambda: self.toggle_idle_mode(False))
        try:
            menu.tk_popup(ev.x_root, ev.y_root)
        finally:
            menu.grab_release()
        return "break"

    def _idle_on_release(self, ev):
        """一次按键结束：刷高亮 + 决定要不要弹补全。"""
        self._idle_schedule_color()
        if ev.keysym in ("Up", "Down", "Tab", "Escape", "Return", "KP_Enter",
                         "Shift_L", "Shift_R", "Control_L", "Control_R",
                         "Alt_L", "Alt_R", "Left", "Right", "Home", "End"):
            return
        if ev.char and (ev.char.isalnum() or ev.char == "_"):
            self._idle_schedule_complete()
        else:
            self._idle_hide_complete()

    def _idle_schedule_complete(self):
        if getattr(self, "_idle_comp_job", None) is not None:
            try:
                self.idle_text.after_cancel(self._idle_comp_job)
            except Exception:
                pass
        try:
            self._idle_comp_job = self.idle_text.after(80, self._idle_show_complete)
        except Exception:
            self._idle_comp_job = None

    def _idle_on_paste(self, _ev):
        if self._idle_busy:
            return "break"
        try:
            data = self.root.clipboard_get()
        except Exception:
            return "break"
        data = data.replace("\r\n", "\n").replace("\r", "\n").rstrip("\n")
        self._idle_clamp()
        self.idle_text.insert("insert", data)
        self._idle_schedule_color()
        return "break"

    def _idle_history(self, step):
        if not self._idle_history:
            return
        self._idle_hist_pos = max(0, min(len(self._idle_history),
                                         self._idle_hist_pos + step))
        t = self.idle_text
        try:
            t.delete("idle_input", "end-1c")
        except Exception:
            return
        if self._idle_hist_pos < len(self._idle_history):
            t.insert("end", self._idle_history[self._idle_hist_pos])
        t.mark_set("insert", "end-1c")
        self._idle_colorize()

    def _idle_on_return(self, _ev):
        self._idle_hide_complete()
        if self._idle_busy:
            self.root.bell()
            return "break"
        t = self.idle_text
        t.mark_set("insert", "end-1c")
        try:
            typed = t.get("idle_input", "end-1c")
        except Exception:
            typed = ""
        # 手快按回车时 35ms 防抖可能还没跑，先把这一行着色定下来，
        # 免得执行过的行留在白字状态
        self._idle_colorize()
        t.insert("end-1c", "\n")
        self._idle_tail = False
        self._idle_consume(typed)
        return "break"

    # ---------------- 历史（跨会话）----------------
    def _idle_jump_to(self, ev):
        """报错行的「↪ 跳到第 N 行」被点击时，回到编辑器对应位置。"""
        target = getattr(self, "_idle_jump_target", None)
        if not target:
            return "break"
        path, line = target
        try:
            self.open_path_at(path, int(line))
        except Exception:
            pass
        return "break"

    def _idle_add_jump(self, path, line):
        if not path or path == "<shell>" or not line:
            return
        self._idle_jump_target = (path, line)
        self._idle_write("  \u21aa jump to %s:%d\n"
                         % (os.path.basename(path), int(line)), "jump")

    def _idle_load_history(self):
        try:
            import json

            with open(HISTORY_PATH, "r", encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, list):
                return [str(x) for x in data if str(x).strip()][-400:]
        except Exception:
            pass
        return []

    def _idle_save_history(self):
        try:
            import json

            with open(HISTORY_PATH, "w", encoding="utf-8") as f:
                json.dump(self._idle_history[-400:], f, ensure_ascii=False)
        except Exception:
            pass

    # ---------------- 执行 ----------------
    def _idle_consume(self, typed):
        line = typed.rstrip("\n")
        if self._idle_buffer:
            if not line.strip():
                buf, self._idle_buffer = self._idle_buffer, ""
                self._idle_exec(buf)
                return
            self._idle_buffer += "\n" + line
        else:
            if not line.strip():
                self._idle_prompt()
                return
            self._idle_buffer = line

        if _needs_more(self._idle_buffer):
            last = self._idle_buffer.split("\n")[-1]
            indent = _split_indent(last)
            head = last.strip().split(" ", 1)[0].rstrip(":")
            if head in BLOCK_HEADS or last.strip().endswith(":"):
                indent += INDENT
            self._idle_prompt(cont=True, indent=indent)
            return
        buf, self._idle_buffer = self._idle_buffer, ""
        self._idle_exec(buf)

    def _idle_exec(self, buf):
        s = buf.strip()
        if s in ("exit", "quit", ":q", "idle off"):
            self.toggle_idle_mode(False)
            return
        if s == "clear":
            self.idle_text.delete("1.0", "end")
            self._idle_tail = False
            self._idle_prompt()
            return
        if s == "restart":
            self.idle_restart()
            return
        if s in ("help", "?", ":h"):
            self._idle_write(IDLE_HELP, "note")
            self._idle_prompt()
            return
        if s == "vars":
            self._idle_vars()
            self._idle_prompt()
            return
        if buf and (not self._idle_history or self._idle_history[-1] != buf):
            self._idle_history.append(buf)
            self._idle_save_history()
        self._idle_hist_pos = len(self._idle_history)
        self.idle_run_source(buf, "<shell>")

    def _idle_vars(self):
        interp = self._idle_interp
        if interp is None:
            return
        try:
            from .interpreter import Closure, ImporClass, typename
        except Exception:
            return
        rows = []
        for name in sorted(interp.global_env.store):
            if name.startswith("_"):
                continue
            value = interp.global_env.store[name]
            if callable(value) and not isinstance(value, (Closure, ImporClass)):
                continue
            try:
                kind = typename(value)
            except Exception:
                kind = type(value).__name__
            if kind == "module":
                continue
            try:
                if isinstance(value, Closure):
                    shown = "<def %s>" % name
                elif isinstance(value, ImporClass):
                    shown = "<class %s>" % name
                else:
                    shown = repr(value)
            except Exception:
                shown = "<unreadable>"
            rows.append("%-16s %-8s %s" % (name, kind, shown))
        self._idle_write(("\n".join(rows) + "\n") if rows
                         else "(no variables yet)\n", "note")

    def idle_run_source(self, src, filename="<shell>", fresh=False):
        if self._idle_busy:
            self._idle_write("-- still running --\n", "note")
            return
        self._idle_drop_prompt()
        if fresh or self._idle_interp is None:
            self.idle_interp_new()
        self._idle_busy = True
        self._idle_had_error = False
        self._idle_state_busy()
        if filename not in ("<shell>", None):
            self._idle_write("\u25b6 %s\n" % os.path.basename(filename), "note")
        threading.Thread(target=self._idle_worker, args=(src, filename),
                         daemon=True).start()

    def _idle_worker(self, src, filename):
        from .diagnostics import parse_position, render_diagnostic
        from .interpreter import ImporException
        from .lexer import tokenize
        from .parser import Parser

        lines = src.split("\n")
        try:
            try:
                tree = Parser(tokenize(src)).program()
            except SyntaxError as exc:
                ln, col, msg = parse_position(str(exc))
                diag = render_diagnostic("Syntax Error", msg, ln or 0, col or 0, lines,
                                         filename=filename, color=False)
                self._idle_q.put(("err", diag.rstrip("\n") + "\n"))
                self._idle_q.put(("jump", filename, ln or 0))
            else:
                try:
                    value = self._idle_interp.run(tree)
                except ImporException as exc:
                    raw = "%s: %s" % (exc.name, exc.msg)
                    diag = render_diagnostic(
                        "Runtime Error", self._idle_diag_text(raw),
                        exc.lineno or 0, getattr(exc, "col", 0) or 0, lines,
                        filename=filename, subject=exc.name, color=False)
                    self._idle_q.put(("err", diag.rstrip("\n") + "\n"))
                    self._idle_q.put(("jump", filename, exc.lineno or 0))
                except SystemExit:
                    self._idle_q.put(("note", "-- program called exit --\n"))
                else:
                    if value is not None:
                        try:
                            self._idle_q.put(("ok", repr(value) + "\n"))
                        except Exception:
                            pass
        except BaseException as exc:
            self._idle_q.put(("err", "internal error: %s: %s\n"
                              % (type(exc).__name__, exc)))
        self._idle_q.put(("done", time.perf_counter()))

    @staticmethod
    def _idle_diag_text(raw):
        """英文模式下没有译文的异常消息会被诊断层清空，这里退化成异常名。"""
        try:
            from . import lang as _lang

            if _lang.is_en():
                try:
                    from . import messages

                    tr = messages.tr(raw)
                    if tr and not messages.has_cjk(tr):
                        return raw
                except Exception:
                    pass
                return raw.split(":", 1)[0].strip()
        except Exception:
            pass
        return raw

    def _idle_pump(self):
        if getattr(self, "idle_shell", None) is None:
            return
        try:
            while True:
                item = self._idle_q.get_nowait()
                if item[0] == "done":
                    self._idle_busy = False
                    self._idle_prompt()
                    if getattr(self, "_idle_had_error", False):
                        self._idle_state_error()
                    continue
                if item[0] == "err":
                    self._idle_had_error = True
                if item[0] == "jump":
                    self._idle_add_jump(item[1], item[2])
                    continue
                self._idle_write(item[1], item[0])
        except queue.Empty:
            pass
        except Exception:
            pass
        try:
            self.root.after(40, self._idle_pump)
        except Exception:
            pass

    # ---------------- 与 IDE 缝合 ----------------
    def idle_run_current(self):
        """IDLE 模式下 F5：把当前标签的源码跑进 Shell，而不是弹输出窗。"""
        pane = self.current_pane()
        if pane is None:
            return
        src = pane.text.get("1.0", "end-1c")
        self.idle_run_source(src, pane.path or "<editor>", fresh=True)
        self._idle_stretch(300)
        self.idle_focus()

    def _idle_stretch(self, at_least=260):
        """跑完把 Shell 拉到至少 at_least 高，别让输出挤在一条缝里。"""
        try:
            cur = int(self.center.panecget(self.idle_shell, "height") or 0)
        except Exception:
            cur = 0
        if cur < at_least:
            try:
                self.center.paneconfig(self.idle_shell, height=at_least)
            except Exception:
                pass
