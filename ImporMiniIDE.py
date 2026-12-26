#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Impor Mini IDE -- an IDLE-style Shell + editor for Impor (I++).

Same two-window idea as IDLE (a Shell with a prompt, plus plain editor
windows that run into it), rebuilt in the visual language of ImporStudio:
dark chrome, rounded controls, hairlines, a real status line.

What IDLE cannot give you, and this one can:
  * Blocks are indentation-only, no colon after if / while / def. The editor
    auto-indents the body and the gutter draws the block bars.
  * F5 interprets the buffer, Ctrl+F5 compiles the same file with the C
    backend (`impor build`), F6 runs `impor lint --style`.
  * Errors are the language's own four-part report: where / what / why / fix.

Run:  pythonw ImporMiniIDE.py [file.impor]
"""
from __future__ import annotations

import os
import queue
import re
import subprocess
import sys
import threading
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import tkinter as tk
from tkinter import filedialog, messagebox, ttk
from tkinter import font as tkfont

_FATAL = None
try:
    from impor import lang as impor_lang

    impor_lang.set_language(os.environ.get("IMPOR_LANG") or "en")

    from impor import __version__
    from impor.lexer import KEYWORDS, tokenize
    from impor.parser import Parser
    from impor.interpreter import ImporException, Interpreter
    from impor.diagnostics import parse_position, render_diagnostic
except Exception as _exc:  # pragma: no cover - startup guard
    _FATAL = "%s: %s" % (type(_exc).__name__, _exc)

try:
    from impor.builtins import BUILTIN_DOCS as _BUILTIN_DOCS

    BUILTINS = frozenset(_BUILTIN_DOCS)
except Exception:  # pragma: no cover
    BUILTINS = frozenset()

INDENT = 4
BLOCK_HEADS = {
    "if", "elseif", "else", "while", "for", "def", "func", "fn", "class",
    "try", "catch", "finally", "switch", "case", "default", "until", "with",
    "repeat", "loop",
}

PROMPT = "impor> "
CONT = "  ...> "
SEP = "   \u00b7   "

THEMES = {
    "dark": {
        "bg": "#0d1117", "chrome": "#0f141c", "chrome_border": "#1c232e",
        "fg": "#d5dde8", "fg_bright": "#eef2f8", "muted": "#6b7688",
        "accent": "#7aa2f7", "accent_hover": "#8fb4ff", "on_accent": "#0b0e14",
        "sel": "#2a3f5f", "sel_fg": "#ffffff",
        "prompt": "#7aa2f7", "out": "#d5dde8", "err": "#f7768e",
        "ok": "#9ece6a", "note": "#6b7688",
        "gutter_bg": "#0b0f15", "gutter_fg": "#4d5666", "gutter_cur": "#7aa2f7",
        "guide": "#1b2330", "guide_head": "#33507a",
        "kw": "#ff9e64", "head": "#ffb37a", "str": "#9ece6a", "com": "#556079",
        "num": "#c0a3ff", "builtin": "#c8a6ff",
        "curline": "#141a23", "errline": "#3a2026",
        "btn_fg": "#9aa7b8", "btn_hover": "#1b2432",
        "scroll": "#2a3340", "scroll_trough": "#0c1017",
        "rule": "#1c232e",
    },
    "light": {
        "bg": "#ffffff", "chrome": "#f7f8fa", "chrome_border": "#e3e7ee",
        "fg": "#1f2328", "fg_bright": "#0b1220", "muted": "#6b7280",
        "accent": "#2563eb", "accent_hover": "#1d4ed8", "on_accent": "#ffffff",
        "sel": "#cfe0ff", "sel_fg": "#0b1220",
        "prompt": "#2563eb", "out": "#1f2328", "err": "#b42318",
        "ok": "#157f3c", "note": "#6b7280",
        "gutter_bg": "#fafbfc", "gutter_fg": "#b6bdc8", "gutter_cur": "#2563eb",
        "guide": "#e8ebf0", "guide_head": "#a8c0ee",
        "kw": "#d9480f", "head": "#b35c00", "str": "#1a7f37", "com": "#b0453c",
        "num": "#7c3aed", "builtin": "#6d28d9",
        "curline": "#f2f6ff", "errline": "#fff1f0",
        "btn_fg": "#3f4650", "btn_hover": "#e9edf3",
        "scroll": "#c9ced6", "scroll_trough": "#f2f3f5",
        "rule": "#e3e7ee",
    },
}

HELP_TEXT = """Impor Shell commands

  help            this text
  help()          list built-in functions
  help(name)      syntax entry, e.g. help(print) or help(if)
  vars            show what you defined (built-ins hidden)
  clear           clear the shell
  restart         restart the interpreter (drops every name)
  exit / quit     close the shell

Blocks are indentation only -- no colon:
  if x > 0
      print(x)
Press Enter after the header, keep the body indented, then a blank line runs it.

Keys: F5 run   F6 lint   Ctrl+F5 build exe   F1 syntax reference
"""

TOKEN_RE = re.compile(
    r'(?P<str>"(?:[^"\\\n]|\\.)*"?|\'(?:[^\'\\\n]|\\.)*\'?)'
    r"|(?P<com>//[^\n]*|##[^\n]*)"
    r"|(?P<num>\b\d+(?:\.\d+)?\b)"
    r"|(?P<name>[A-Za-z_][A-Za-z0-9_]*)"
)


# ---------------------------------------------------------------- helpers
def split_indent(line: str) -> int:
    n = 0
    for ch in line:
        if ch == " ":
            n += 1
        elif ch == "\t":
            n += INDENT
        else:
            break
    return n


def needs_more(text: str) -> bool:
    """True when the shell should keep reading (open block / indented body)."""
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


def pick_family(wanted, fallback) -> str:
    try:
        fams = set(tkfont.families())
    except Exception:
        return fallback
    for name in wanted:
        if name in fams:
            return name
    return fallback


def apply_icon(win) -> None:
    try:
        from impor.icons import apply_window_icon

        apply_window_icon(win)
    except Exception:
        pass


def hline(parent, color, side="top") -> tk.Frame:
    line = tk.Frame(parent, height=1, bd=0, bg=color)
    line.pack(side=side, fill="x")
    return line


def round_rect(cv, x1, y1, x2, y2, r, **kw):
    """Rounded rectangle on a Canvas (smooth polygon: the cheapest Tk trick)."""
    pts = [
        x1 + r, y1, x2 - r, y1, x2, y1, x2, y1 + r,
        x2, y2 - r, x2, y2, x2 - r, y2, x1 + r, y2,
        x1, y2, x1, y2 - r, x1, y1 + r, x1, y1,
    ]
    return cv.create_polygon(pts, smooth=True, **kw)


class RButton(tk.Canvas):
    """Flat, rounded, hover-aware button -- Tk's own buttons look dated."""

    def __init__(self, parent, text, command, font, kind="ghost", height=26, padx=13):
        super().__init__(parent, height=height, bd=0, highlightthickness=0,
                         cursor="hand2", takefocus=0)
        self.text = text
        self.command = command
        self.font = font
        self.kind = kind
        self.padx = padx
        self.theme = THEMES["dark"]
        self._hover = False
        self._w = font.measure(text) + 2 * padx
        self.configure(width=self._w, bg=self.theme["chrome"])
        self.bind("<Enter>", self._enter)
        self.bind("<Leave>", self._leave)
        self.bind("<Button-1>", self._press)
        self.bind("<ButtonRelease-1>", self._release)
        self.bind("<Configure>", lambda e: self._draw())
        self._draw()

    def set_theme(self, theme) -> None:
        self.theme = theme
        self.configure(bg=theme["chrome"], width=font_width(self.font, self.text, self.padx))
        self._draw()

    def _enter(self, _e):
        self._hover = True
        self._draw()

    def _leave(self, _e):
        self._hover = False
        self._draw()

    def _press(self, _e):
        self._draw(pressed=True)

    def _release(self, _e):
        self._draw()
        if self.command:
            self.command()

    def _draw(self, pressed: bool = False) -> None:
        t = self.theme
        w = self.winfo_width() or int(float(self["width"]))
        h = self.winfo_height() or 26
        self.delete("all")
        if self.kind == "primary":
            fill = t["accent_hover"] if (self._hover or pressed) else t["accent"]
            fg = t["on_accent"]
        else:
            fill = t["btn_hover"] if (self._hover or pressed) else t["chrome"]
            fg = t["fg_bright"] if self._hover else t["btn_fg"]
        round_rect(self, 1, 1, w - 1, h - 1, 7, fill=fill, outline="")
        self.create_text(w / 2.0, h / 2.0, text=self.text, fill=fg, font=self.font)


def font_width(font, text, padx) -> int:
    try:
        return font.measure(text) + 2 * padx
    except Exception:
        return 90


def setup_ttk(root: tk.Misc, theme: dict) -> None:
    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    for name in ("Impor.Vertical.TScrollbar", "Impor.Horizontal.TScrollbar"):
        style.configure(
            name, background=theme["scroll"], troughcolor=theme["scroll_trough"],
            bordercolor=theme["scroll_trough"], darkcolor=theme["scroll"],
            lightcolor=theme["scroll"], arrowcolor=theme["muted"], gripcount=0,
            arrowsize=9, relief="flat", width=10,
        )
        style.map(name, background=[("active", theme["accent"])])


def status_segment(parent, text, font, bold=False):
    label = tk.Label(parent, text=text, bd=0, padx=0, pady=4, font=font,
                     anchor="w")
    label.pack(side="left", padx=(10, 0))
    return label


# ---------------------------------------------------------------- shell
class Shell(tk.Tk):
    """The main window: an interactive prompt that owns one interpreter."""

    def __init__(self) -> None:
        super().__init__()
        self.theme_name = "dark"
        self.theme = dict(THEMES[self.theme_name])
        self.mono = pick_family(
            ("Cascadia Mono", "Consolas", "Lucida Console", "DejaVu Sans Mono"),
            "TkFixedFont",
        )
        self.ui = pick_family(("Segoe UI", "Microsoft YaHei UI", "Helvetica"), "TkDefaultFont")
        self.font = tkfont.Font(family=self.mono, size=11)
        self.ui_font = tkfont.Font(family=self.ui, size=9)
        self.ui_bold = tkfont.Font(family=self.ui, size=9, weight="bold")

        self.q: "queue.Queue[tuple]" = queue.Queue()
        self.interp = None
        self.busy = False
        self.buffer = ""
        self.history: list[str] = []
        self.hist_pos = 0
        self.editors: list["Editor"] = []
        self._prompt_len = 0
        self._prompt_tail = False
        self._closing = False
        self._buttons: list[RButton] = []
        self._frames: list[tuple] = []      # (widget, role)

        self.title("Impor Shell \u00b7 Impor (I++) %s" % __version__)
        self.geometry("980x620")
        self.minsize(600, 360)
        apply_icon(self)
        setup_ttk(self, self.theme)

        self._build_menu()
        self._build_body()
        self.apply_theme()
        self.new_interp()
        self._banner()
        self.after(25, self._pump)
        self.text.focus_set()
        self.protocol("WM_DELETE_WINDOW", self._on_close)

    # -- layout ----------------------------------------------------------
    def _build_body(self) -> None:
        # bottom edge first, then the body takes the rest
        self.status_bar = tk.Frame(self, bd=0, height=28)
        self.status_bar.pack(side="bottom", fill="x")
        self._frames.append((self.status_bar, "chrome"))
        self.status_left = tk.Label(self.status_bar, bd=0, font=self.ui_font, anchor="w")
        self.status_left.pack(side="left", padx=(12, 0), pady=5)
        self.status_right = tk.Label(self.status_bar, bd=0, font=self.ui_font, anchor="e")
        self.status_right.pack(side="right", padx=(0, 12), pady=5)
        hline(self, self.theme["chrome_border"], side="top")
        self._frames.append((hline.__self__ if False else self, None))

        self.toolbar = tk.Frame(self, bd=0, height=38)
        self.toolbar.pack(side="top", fill="x")
        self._frames.append((self.toolbar, "chrome"))
        self._direct_toolbar()
        rule_top = hline(self, self.theme["chrome_border"], side="top")
        self._rules = [rule_top]

        host = tk.Frame(self, bd=0)
        self.text = tk.Text(
            host, wrap="word", bd=0, highlightthickness=0, undo=False,
            padx=16, pady=12, insertwidth=2, font=self.font, tabs=(INDENT * 8),
            spacing1=1, spacing3=1,
        )
        sb = ttk.Scrollbar(host, orient="vertical", command=self.text.yview,
                           style="Impor.Vertical.TScrollbar")
        self.text.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.text.pack(side="left", fill="both", expand=True)
        host.pack(fill="both", expand=True)
        self._frames.append((host, "bg"))

        for tag in ("prompt", "out", "err", "ok", "note", "rule"):
            self.text.tag_configure(tag, font=self.font)

        self.text.bind("<Return>", self._on_return)
        self.text.bind("<Key>", self._on_key)
        self.text.bind("<<Paste>>", self._on_paste)
        self.text.bind("<Button-1>", self._on_click)

    def _direct_toolbar(self) -> None:
        for text, cmd in (("Restart", self.restart), ("Clear", self.clear_shell),
                          ("Variables", lambda: self._exec("vars"))):
            btn = RButton(self.toolbar, text, cmd, self.ui_font)
            btn.pack(side="left", padx=(10, 0), pady=6)
            self._buttons.append(btn)
        self.theme_btn = RButton(self.toolbar, "Light", self.toggle_theme, self.ui_font)
        self.theme_btn.pack(side="right", padx=(0, 10), pady=6)
        self._buttons.append(self.theme_btn)

    def _build_menu(self) -> None:
        bar = tk.Menu(self)
        self.config(menu=bar)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="New File", accelerator="Ctrl+N", command=self.new_file)
        m.add_command(label="Open...", accelerator="Ctrl+O", command=self.open_file)
        m.add_separator()
        m.add_command(label="Save Shell Log...", command=self.save_log)
        m.add_separator()
        m.add_command(label="Exit", command=self._on_close)
        bar.add_cascade(label="File", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Copy", accelerator="Ctrl+C",
                      command=lambda: self.text.event_generate("<<Copy>>"))
        m.add_command(label="Select All", accelerator="Ctrl+A", command=self._select_all)
        m.add_separator()
        m.add_command(label="Clear Shell", command=self.clear_shell)
        bar.add_cascade(label="Edit", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Restart Interpreter", accelerator="F6", command=self.restart)
        m.add_command(label="Show Variables", command=lambda: self._exec("vars"))
        m.add_command(label="Clear Shell", command=self.clear_shell)
        bar.add_cascade(label="Shell", menu=m)

        m = tk.Menu(bar, tearoff=0)
        self.var_theme = tk.StringVar(value=self.theme_name)
        m.add_radiobutton(label="Dark", value="dark", variable=self.var_theme,
                          command=lambda: self.set_theme("dark"))
        m.add_radiobutton(label="Light", value="light", variable=self.var_theme,
                          command=lambda: self.set_theme("light"))
        m.add_separator()
        m.add_command(label="Bigger Font", accelerator="Ctrl++", command=lambda: self.set_font(1))
        m.add_command(label="Smaller Font", accelerator="Ctrl+-", command=lambda: self.set_font(-1))
        m.add_separator()
        self.var_zh = tk.BooleanVar(value=impor_lang.is_zh())
        m.add_checkbutton(label="Chinese diagnostics", variable=self.var_zh,
                          command=self._toggle_lang)
        bar.add_cascade(label="Options", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Impor Syntax Reference", accelerator="F1",
                      command=lambda: show_syntax_ref(self))
        m.add_command(label="About", command=self._about)
        bar.add_cascade(label="Help", menu=m)

        self.bind_all("<Control-n>", lambda e: self.new_file())
        self.bind_all("<Control-o>", lambda e: self.open_file())
        self.bind_all("<F6>", lambda e: self.restart())
        self.bind_all("<F1>", lambda e: show_syntax_ref(self))
        self.bind_all("<Control-plus>", lambda e: self.set_font(1))
        self.bind_all("<Control-minus>", lambda e: self.set_font(-1))

    # -- theme -----------------------------------------------------------
    def apply_theme(self) -> None:
        t = self.theme
        self.configure(bg=t["bg"])
        for widget, role in self._frames:
            if role == "chrome":
                widget.configure(bg=t["chrome"])
            elif role == "bg":
                widget.configure(bg=t["bg"])
        for rule in getattr(self, "_rules", []):
            rule.configure(bg=t["chrome_border"])
        for btn in self._buttons:
            btn.set_theme(t)
        self.status_bar.configure(bg=t["chrome"])
        self.status_left.configure(bg=t["chrome"], fg=t["fg"], text=self._idle_status())
        self.status_right.configure(bg=t["chrome"], fg=t["muted"], text=self.header_right())
        self.theme_btn.text = "Light" if self.theme_name == "dark" else "Dark"
        self.theme_btn.set_theme(t)
        self.text.configure(
            bg=t["bg"], fg=t["out"], insertbackground=t["accent"],
            selectbackground=t["sel"], selectforeground=t["sel_fg"],
        )
        for tag in ("prompt", "out", "err", "ok", "note"):
            self.text.tag_configure(tag, foreground=t[tag])
        self.text.tag_configure("rule", foreground=t["rule"])
        setup_ttk(self, t)
        for ed in list(self.editors):
            ed.apply_theme()

    def header_right(self) -> str:
        return "Impor (I++) %s%s%s" % (__version__, SEP, self.theme_name)

    def set_theme(self, name: str) -> None:
        self.theme_name = name
        self.theme = dict(THEMES[name])
        self.var_theme.set(name)
        self.apply_theme()

    def toggle_theme(self) -> None:
        self.set_theme("light" if self.theme_name == "dark" else "dark")

    def set_font(self, delta: int) -> None:
        size = max(7, min(28, int(self.font.cget("size")) + delta))
        self.font.configure(size=size)
        for ed in list(self.editors):
            ed.set_font(size)

    def _toggle_lang(self) -> None:
        impor_lang.set_language("zh" if self.var_zh.get() else "en")
        self.write("-- diagnostics language: %s --\n" % impor_lang.current(), "note")
        self._prompt()

    def _idle_status(self) -> str:
        return "ready%sinterpreter%sblocks: indentation, no colon" % (SEP, SEP)

    def _set_status(self, left: str, right: str | None = None) -> None:
        self.status_left.configure(text=left)
        if right is not None:
            self.status_right.configure(text=right)

    # -- shell I/O -------------------------------------------------------
    def write(self, s: str, tag: str = "out") -> None:
        try:
            self.text.insert("end-1c", s, tag)
            self.text.see("end")
        except tk.TclError:
            pass

    def _prompt(self, cont: bool = False, indent: int = 0) -> None:
        head = CONT if cont else PROMPT
        self.write(head, "prompt")
        self._prompt_len = len(head)
        self._prompt_tail = True
        self.text.mark_set("input_start", "end-1c")
        self.text.mark_gravity("input_start", "left")
        if indent:
            # auto-indent the body of a block; it is part of the code, so it
            # sits after input_start and gets captured with what you type
            self.write(" " * indent, "prompt")
        self.text.mark_set("insert", "end-1c")

    def _drop_prompt(self) -> None:
        if not self._prompt_tail:
            return
        try:
            start = self.text.index("input_start - %dc" % self._prompt_len)
            self.text.delete(start, "end-1c")
        except tk.TclError:
            pass
        self._prompt_tail = False
        self.text.mark_set("input_start", "end-1c")
        self.text.mark_gravity("input_start", "left")
        try:
            if self.text.get("insert linestart", "insert").strip():
                self.text.insert("end-1c", "\n")
        except tk.TclError:
            pass

    def clear_shell(self) -> None:
        if self.busy:
            return
        self.text.delete("1.0", "end")
        self._prompt_tail = False
        self._prompt()

    def _banner(self) -> None:
        t = self.theme
        self.write("Impor (I++) %s" % __version__, "prompt")
        self.write(SEP + "IDLE-style Shell" + SEP + "English UI\n", "note")
        self.write("\u2500" * 62 + "\n", "rule")
        self.write("Blocks are indentation only, no colon.\n", "note")
        self.write("    if x > 0        \u2190 Enter, then keep the body indented\n\n", "note")
        self.write("help commands" + SEP + "F1 syntax reference" + SEP
                   + "F5 in an editor runs the file here\n\n", "note")
        self._prompt()

    # -- keyboard guard --------------------------------------------------
    def _on_click(self, _ev):
        self.after(1, self._clamp_caret)
        return None

    def _clamp_caret(self) -> None:
        try:
            if self.text.compare("insert", "<", "input_start"):
                self.text.mark_set("insert", "end-1c")
        except tk.TclError:
            pass

    def _on_key(self, ev):
        if ev.state & 0x4:  # Control held: let Tk handle copy/select/paste
            if ev.keysym.lower() in ("c", "a", "v", "x"):
                return None
            return "break"
        if ev.keysym in ("Left", "Home"):
            try:
                if self.text.compare("insert", "<=", "input_start"):
                    return "break"
            except tk.TclError:
                pass
            return None
        if ev.keysym in ("Shift_L", "Shift_R", "Control_L", "Control_R", "Alt_L", "Alt_R",
                         "Caps_Lock", "Num_Lock", "Escape", "Tab", "Right", "End",
                         "Prior", "Next", "F1", "F5", "F6", "F7", "F8", "F9",
                         "F10", "F11", "F12", "Super_L"):
            return None
        if ev.keysym == "Up":
            self._history(-1)
            return "break"
        if ev.keysym == "Down":
            self._history(1)
            return "break"
        if ev.keysym in ("BackSpace", "Delete"):
            try:
                if self.text.compare("insert", "<=", "input_start"):
                    return "break"
            except tk.TclError:
                pass
            return None
        if self.busy:
            self.bell()
            return "break"
        if ev.char and ev.char >= " ":
            self._clamp_caret()
        return None

    def _on_paste(self, _ev):
        if self.busy:
            self.bell()
            return "break"
        try:
            data = self.clipboard_get()
        except tk.TclError:
            return "break"
        data = data.replace("\r\n", "\n").replace("\r", "\n").rstrip("\n")
        self._clamp_caret()
        self.text.insert("insert", data)
        self.text.see("end")
        return "break"

    def _on_return(self, _ev):
        if self.busy:
            self.bell()
            return "break"
        self.text.mark_set("insert", "end-1c")
        try:
            typed = self.text.get("input_start", "end-1c")
        except tk.TclError:
            typed = ""
        self.text.insert("end-1c", "\n")
        self._prompt_tail = False
        self._consume(typed)
        return "break"

    # -- shell execution -------------------------------------------------
    def _consume(self, typed: str) -> None:
        line = typed.rstrip("\n")
        if self.buffer:
            if not line.strip():
                buf, self.buffer = self.buffer, ""
                self._exec(buf)
                return
            self.buffer += "\n" + line
        else:
            if not line.strip():
                self._prompt()
                return
            self.buffer = line

        if needs_more(self.buffer):
            last = self.buffer.split("\n")[-1]
            indent = split_indent(last)
            head = last.strip().split(" ", 1)[0].rstrip(":")
            if head in BLOCK_HEADS or last.strip().endswith(":"):
                indent += INDENT
            self._prompt(cont=True, indent=indent)
            return
        buf, self.buffer = self.buffer, ""
        self._exec(buf)

    def _exec(self, buf: str) -> None:
        s = buf.strip()
        if s in ("exit", "quit", ":q"):
            self._on_close()
            return
        if s == "clear":
            self.text.delete("1.0", "end")
            self._prompt_tail = False
            self._prompt()
            return
        if s == "restart":
            self.new_interp()
            self.write("-- interpreter restarted --\n", "note")
            self._prompt()
            return
        if s == "vars":
            self._dump_vars()
            self._prompt()
            return
        if s in ("help", ":h", "?"):
            self.write(HELP_TEXT, "note")
            self._prompt()
            return
        if s == "help()":
            self.write("  ".join(sorted(BUILTINS)) + "\n" if BUILTINS else "(no built-ins)\n", "note")
            self._prompt()
            return
        if s.startswith("help(") and s.endswith(")"):
            self._help_entry(s[5:-1].strip().strip("\"'"))
            self._prompt()
            return

        if buf and (not self.history or self.history[-1] != buf):
            self.history.append(buf)
        self.hist_pos = len(self.history)
        self.run_source(buf, "<shell>", prompt_after=True)

    def _help_entry(self, name: str) -> None:
        try:
            from impor.syntax_ref import format_entry

            text = format_entry(name)
        except Exception:
            text = None
        if text:
            self.write(text.rstrip("\n") + "\n", "note")
            return
        doc = _BUILTIN_DOCS.get(name) if BUILTINS else None
        if doc:
            self.write("%s: %s\n" % (name, doc), "note")
            return
        self.write("(no entry for %r -- try help() for the built-in list)\n" % name, "err")

    def _dump_vars(self) -> None:
        """List only what the user created; built-ins are always there."""
        if self.interp is None:
            return
        try:
            from impor.interpreter import Closure, ImporClass, typename
        except Exception:
            return
        rows = []
        for name in sorted(self.interp.global_env.store):
            if name.startswith("_"):
                continue
            value = self.interp.global_env.store[name]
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
        if not rows:
            self.write("(no variables yet -- only built-ins are defined)\n", "note")
            return
        self.write("\n".join(rows) + "\n", "note")

    def new_interp(self) -> None:
        self.interp = Interpreter(
            log_cb=lambda text: self.q.put(("out", text + "\n")),
            gui_root=self,
        )

    def restart(self) -> None:
        if self.busy:
            self.bell()
            return
        self.new_interp()
        self.write("-- interpreter restarted --\n", "note")
        self._prompt()

    def run_source(self, src: str, filename: str = "<shell>",
                   prompt_after: bool = True, fresh: bool = False) -> None:
        if self.busy:
            self.write("-- still running, wait a moment --\n", "note")
            return
        self._drop_prompt()
        if fresh:
            self.new_interp()
        self.busy = True
        self._set_status("\u25b6 running%s..." % SEP)
        if filename != "<shell>":
            self.write("\u25b6 %s\n" % os.path.basename(filename), "note")
        threading.Thread(
            target=self._worker, args=(src, filename, prompt_after), daemon=True
        ).start()

    @staticmethod
    def _diagnostic_text(raw: str) -> str:
        """English mode drops messages that are not translated yet."""
        if impor_lang.is_en():
            try:
                from impor import messages

                translated = messages.tr(raw)
                if translated and not messages.has_cjk(translated):
                    return raw
            except Exception:
                pass
            return raw.split(":", 1)[0].strip()
        return raw

    def _worker(self, src: str, filename: str, prompt_after: bool) -> None:
        t0 = time.perf_counter()
        lines = src.split("\n")
        try:
            try:
                tree = Parser(tokenize(src)).program()
            except SyntaxError as exc:
                ln, col, msg = parse_position(str(exc))
                diag = render_diagnostic(
                    "Syntax Error", msg, ln or 0, col or 0, lines,
                    filename=filename, subject="\u8bed\u6cd5\u9519\u8bef", color=False,
                )
                self.q.put(("err", diag.rstrip("\n") + "\n", ln or 0))
            else:
                try:
                    value = self.interp.run(tree)
                except ImporException as exc:
                    raw = "%s: %s" % (exc.name, exc.msg)
                    diag = render_diagnostic(
                        "Runtime Error", self._diagnostic_text(raw),
                        exc.lineno or 0, getattr(exc, "col", 0) or 0, lines,
                        filename=filename, subject=exc.name, color=False,
                    )
                    self.q.put(("err", diag.rstrip("\n") + "\n", exc.lineno or 0))
                except SystemExit:
                    self.q.put(("note", "-- program called exit --\n", 0))
                else:
                    if value is not None:
                        try:
                            shown = repr(value)
                        except Exception:
                            shown = "<value>"
                        self.q.put(("ok", shown + "\n", 0))
        except BaseException as exc:  # never let a worker die silently
            self.q.put(("err", "internal error: %s: %s\n%s\n"
                        % (type(exc).__name__, exc, traceback.format_exc(limit=3)), 0))
        self.q.put(("done", time.perf_counter() - t0, prompt_after))

    def _pump(self) -> None:
        if self._closing:
            return
        try:
            while True:
                item = self.q.get_nowait()
                kind = item[0]
                if kind == "done":
                    self.busy = False
                    self._set_status("done in %.1f ms%sinterpreter" % (item[1] * 1000.0, SEP))
                    if item[2]:
                        self._prompt()
                    self.text.focus_set()
                    continue
                self.write(item[1], kind if kind in ("out", "err", "ok", "note") else "out")
                if kind == "err":
                    for ed in list(self.editors):
                        ed.mark_error(item[2])
        except queue.Empty:
            pass
        self.after(25, self._pump)

    def _history(self, step: int) -> None:
        if not self.history:
            return
        self.hist_pos = max(0, min(len(self.history), self.hist_pos + step))
        try:
            self.text.delete("input_start", "end-1c")
        except tk.TclError:
            return
        if self.hist_pos < len(self.history):
            self.text.insert("end", self.history[self.hist_pos])
        self.text.mark_set("insert", "end-1c")

    def _select_all(self) -> None:
        self.text.tag_add("sel", "1.0", "end-1c")

    # -- files -----------------------------------------------------------
    def new_file(self):
        ed = Editor(self)
        ed.apply_theme()
        return ed

    def open_file(self) -> None:
        path = filedialog.askopenfilename(
            title="Open Impor file",
            filetypes=[("Impor source", "*.impor"), ("All files", "*.*")],
            initialdir=HERE,
        )
        if path:
            self.open_path(path)

    def open_path(self, path: str):
        ed = self.new_file()
        ed.load(path)
        return ed

    def save_log(self) -> None:
        path = filedialog.asksaveasfilename(
            title="Save shell log", defaultextension=".txt",
            filetypes=[("Text", "*.txt"), ("All files", "*.*")],
        )
        if not path:
            return
        try:
            with open(path, "w", encoding="utf-8") as f:
                f.write(self.text.get("1.0", "end-1c"))
        except OSError as exc:
            messagebox.showerror("Impor Mini IDE", str(exc), parent=self)

    # -- misc ------------------------------------------------------------
    def _about(self) -> None:
        messagebox.showinfo(
            "About Impor Mini IDE",
            "Impor Mini IDE\n"
            "Impor (I++) %s\n\n"
            "An IDLE-style Shell + editor: one prompt window, plain editor\n"
            "windows that run into it. Blocks are indentation only.\n\n"
            "F5 run   F6 lint   Ctrl+F5 build exe   F6 restart shell\n\n"
            "Tree: %s" % (__version__, HERE),
            parent=self,
        )

    def _on_close(self) -> None:
        dirty = [ed for ed in self.editors if ed.dirty]
        if dirty:
            if not messagebox.askokcancel(
                "Impor Mini IDE",
                "%d file(s) have unsaved changes. Close anyway?" % len(dirty),
                parent=self,
            ):
                return
        self._closing = True
        self.destroy()


# ---------------------------------------------------------------- editor
class Editor(tk.Toplevel):
    """One plain editor window; F5 runs it into the Shell, like IDLE."""

    def __init__(self, shell: Shell) -> None:
        super().__init__(shell)
        self.shell = shell
        self.path = None
        self.dirty = False
        self.error_line = 0
        self.cur_line = 1

        base = int(shell.font.cget("size"))
        self.font = tkfont.Font(family=shell.mono, size=base)
        self.gfont = tkfont.Font(family=shell.mono, size=max(7, base - 2))
        self.ui_font = shell.ui_font
        self._hl_job = None
        self._gutter_job = None
        self._buttons: list[RButton] = []
        self._frames: list[tuple] = []

        self.geometry("1020x700")
        self.minsize(520, 320)
        self._build()
        self._bind_keys()
        self.set_title()
        self.apply_theme()
        self.protocol("WM_DELETE_WINDOW", self.close)

    # -- layout ----------------------------------------------------------
    def _build(self) -> None:
        self.status_bar = tk.Frame(self, bd=0, height=28)
        self.status_bar.pack(side="bottom", fill="x")
        self._frames.append((self.status_bar, "chrome"))
        self.status_left = tk.Label(self.status_bar, bd=0, font=self.ui_font, anchor="w")
        self.status_left.pack(side="left", padx=(12, 0), pady=5)
        self.status_mid = tk.Label(self.status_bar, bd=0, font=self.ui_font, anchor="w")
        self.status_mid.pack(side="left", padx=(16, 0), pady=5)
        self.status_right = tk.Label(self.status_bar, bd=0, font=self.ui_font, anchor="e")
        self.status_right.pack(side="right", padx=(0, 12), pady=5)
        hline(self, self.shell.theme["chrome_border"], side="top")

        self.toolbar = tk.Frame(self, bd=0, height=38)
        self.toolbar.pack(side="top", fill="x")
        self._frames.append((self.toolbar, "chrome"))
        for text, cmd, kind in (("\u25b6  Run", self.run, "primary"),
                                ("Lint", self.lint, "ghost"),
                                ("Build EXE", self.build, "ghost")):
            btn = RButton(self.toolbar, text, cmd, self.ui_font, kind=kind)
            btn.pack(side="left", padx=(10 if kind == "primary" else 4, 0), pady=6)
            self._buttons.append(btn)
        self.theme_btn = RButton(
            self.toolbar,
            "Light" if self.shell.theme_name == "dark" else "Dark",
            self.shell.toggle_theme, self.ui_font,
        )
        self.theme_btn.pack(side="right", padx=(0, 10), pady=6)
        self._buttons.append(self.theme_btn)
        hline(self, self.shell.theme["chrome_border"], side="top")

        self.crumbs = tk.Frame(self, bd=0, height=26)
        self.crumbs.pack(side="top", fill="x")
        self._frames.append((self.crumbs, "chrome"))
        self.crumb_name = tk.Label(self.crumbs, bd=0, font=self.ui_font, anchor="w")
        self.crumb_name.pack(side="left", padx=(14, 0), pady=4)
        self.crumb_path = tk.Label(self.crumbs, bd=0, font=self.ui_font, anchor="w")
        self.crumb_path.pack(side="left", padx=(8, 0), pady=4)
        hline(self, self.shell.theme["chrome_border"], side="top")

        self.hsb = ttk.Scrollbar(self, orient="horizontal",
                                 style="Impor.Horizontal.TScrollbar")
        self.hsb.pack(side="bottom", fill="x")

        host = tk.Frame(self, bd=0)
        self._frames.append((host, "bg"))
        self.gutter = tk.Canvas(host, width=64, bd=0, highlightthickness=0)
        self.gutter.pack(side="left", fill="y")

        self.text = tk.Text(
            host, wrap="none", undo=True, bd=0, highlightthickness=0,
            padx=10, pady=8, insertwidth=2, font=self.font, tabs=(INDENT * 8),
            spacing1=2, spacing3=2,
        )
        self.vsb = ttk.Scrollbar(host, orient="vertical", command=self._yview,
                                 style="Impor.Vertical.TScrollbar")
        self.text.configure(yscrollcommand=self._on_yscroll, xscrollcommand=self.hsb.set)
        self.hsb.configure(command=self.text.xview)
        self.vsb.pack(side="right", fill="y")
        self.text.pack(side="left", fill="both", expand=True)
        host.pack(fill="both", expand=True)

        self._build_menu()

    def _build_menu(self) -> None:
        bar = tk.Menu(self)
        self.config(menu=bar)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="New", accelerator="Ctrl+N", command=lambda: self.shell.new_file())
        m.add_command(label="Open...", accelerator="Ctrl+O", command=self.open_dialog)
        m.add_separator()
        m.add_command(label="Save", accelerator="Ctrl+S", command=self.save)
        m.add_command(label="Save As...", command=lambda: self.save(as_new=True))
        m.add_separator()
        m.add_command(label="Close", accelerator="Ctrl+W", command=self.close)
        bar.add_cascade(label="File", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Undo", accelerator="Ctrl+Z",
                      command=lambda: self.text.event_generate("<<Undo>>"))
        m.add_command(label="Redo", accelerator="Ctrl+Y",
                      command=lambda: self.text.event_generate("<<Redo>>"))
        m.add_separator()
        for label, seq in (("Cut", "<<Cut>>"), ("Copy", "<<Copy>>"), ("Paste", "<<Paste>>")):
            m.add_command(label=label, command=lambda s=seq: self.text.event_generate(s))
        m.add_separator()
        m.add_command(label="Select All", accelerator="Ctrl+A", command=self.select_all)
        bar.add_cascade(label="Edit", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Indent Region", accelerator="Tab", command=lambda: self.indent_region(1))
        m.add_command(label="Dedent Region", accelerator="Shift+Tab", command=lambda: self.indent_region(-1))
        m.add_separator()
        m.add_command(label="Insert Block Skeleton", command=self.insert_block)
        bar.add_cascade(label="Format", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Run Module", accelerator="F5", command=self.run)
        m.add_command(label="Check (lint --style)", accelerator="F6", command=self.lint)
        m.add_separator()
        m.add_command(label="Build EXE (C backend)", accelerator="Ctrl+F5", command=self.build)
        bar.add_cascade(label="Run", menu=m)

        m = tk.Menu(bar, tearoff=0)
        self.var_theme = tk.StringVar(value=self.shell.theme_name)
        m.add_radiobutton(label="Dark", value="dark", variable=self.var_theme,
                          command=lambda: self.shell.set_theme("dark"))
        m.add_radiobutton(label="Light", value="light", variable=self.var_theme,
                          command=lambda: self.shell.set_theme("light"))
        m.add_separator()
        m.add_command(label="Bigger Font", command=lambda: self.shell.set_font(1))
        m.add_command(label="Smaller Font", command=lambda: self.shell.set_font(-1))
        bar.add_cascade(label="Options", menu=m)

        m = tk.Menu(bar, tearoff=0)
        m.add_command(label="Impor Syntax Reference", command=lambda: show_syntax_ref(self))
        bar.add_cascade(label="Help", menu=m)

    def _bind_keys(self) -> None:
        self.text.bind("<Return>", self._on_return)
        self.text.bind("<Tab>", self._on_tab)
        self.text.bind("<Shift-Tab>", lambda e: (self.indent_region(-1), "break")[1])
        self.text.bind("<KeyRelease>", self._on_keyrelease)
        self.text.bind("<<Paste>>", lambda e: self.after(1, self._touch))
        self.text.bind("<ButtonRelease-1>", lambda e: self.after(1, self._on_cursor))
        self.text.bind("<FocusIn>", lambda e: self._on_cursor())
        self.text.bind("<Configure>", lambda e: self._schedule_gutter())
        self.text.bind("<Control-s>", lambda e: (self.save(), "break")[1])
        self.text.bind("<F5>", lambda e: (self.run(), "break")[1])
        self.text.bind("<F6>", lambda e: (self.lint(), "break")[1])
        self.text.bind("<Control-F5>", lambda e: (self.build(), "break")[1])
        self.text.bind("<Control-w>", lambda e: (self.close(), "break")[1])
        self.text.focus_set()

    # -- theme -----------------------------------------------------------
    def apply_theme(self) -> None:
        t = self.shell.theme
        self.configure(bg=t["bg"])
        for widget, role in self._frames:
            widget.configure(bg=t["chrome"] if role == "chrome" else t["bg"])
        self.status_bar.configure(bg=t["chrome"])
        for label in (self.status_left, self.status_mid, self.status_right):
            label.configure(bg=t["chrome"])
        self.status_left.configure(fg=t["fg"])
        self.status_mid.configure(fg=t["muted"])
        self.status_right.configure(fg=t["muted"])
        self.crumb_name.configure(bg=t["chrome"], fg=t["fg_bright"], font=self.shell.ui_bold)
        self.crumb_path.configure(bg=t["chrome"], fg=t["muted"])
        for btn in self._buttons:
            btn.set_theme(t)
        self.theme_btn.text = "Light" if self.shell.theme_name == "dark" else "Dark"
        self.theme_btn.set_theme(t)
        self.text.configure(
            bg=t["bg"], fg=t["fg"], insertbackground=t["accent"],
            selectbackground=t["sel"], selectforeground=t["sel_fg"],
        )
        self.gutter.configure(bg=t["gutter_bg"])
        for name in ("kw", "head", "str", "num", "builtin"):
            self.text.tag_configure(name, foreground=t[name])
        self.text.tag_configure("com", foreground=t["com"], font=self._italic())
        self.text.tag_configure("curline", background=t["curline"])
        self.text.tag_configure("errline", background=t["errline"])
        self.text.tag_raise("sel")
        self.var_theme.set(self.shell.theme_name)
        self._highlight()
        self._schedule_gutter()
        self._on_cursor()

    def _italic(self) -> tkfont.Font:
        if not hasattr(self, "_italic_font"):
            self._italic_font = tkfont.Font(
                family=self.shell.mono, size=int(self.font.cget("size")), slant="italic"
            )
        self._italic_font.configure(size=int(self.font.cget("size")))
        return self._italic_font

    def set_font(self, size: int) -> None:
        self.font.configure(size=size)
        self.gfont.configure(size=max(7, size - 2))
        self._italic_font.configure(size=size) if hasattr(self, "_italic_font") else None
        self._highlight()
        self._schedule_gutter()

    # -- title / status --------------------------------------------------
    def set_title(self) -> None:
        name = os.path.basename(self.path) if self.path else "Untitled"
        self.title("%s%s \u00b7 Impor Editor" % ("\u25cf " if self.dirty else "", name))

    def _update_status(self) -> None:
        try:
            ln, col = (int(x) for x in self.text.index("insert").split("."))
            line = self.text.get("%d.0" % ln, "%d.0 lineend" % ln)
            lvl = split_indent(line) // INDENT
            self.cur_line = ln
            self.status_left.configure(text="Ln %d, Col %d" % (ln, col + 1))
            self.status_mid.configure(text="block %d" % lvl)
            name = os.path.basename(self.path) if self.path else "untitled.impor"
            self.status_right.configure(text="%s%sindentation, no colon" % (name, SEP))
            self.crumb_name.configure(text=name)
            folder = os.path.dirname(self.path) if self.path else "no file yet"
            self.crumb_path.configure(text="\u203a  " + folder)
        except tk.TclError:
            pass

    def _on_cursor(self) -> None:
        self.text.tag_remove("curline", "1.0", "end")
        try:
            self.text.tag_add("curline", "insert linestart", "insert lineend+1c")
        except tk.TclError:
            pass
        self.text.tag_lower("curline")
        self._update_status()
        self._schedule_gutter()

    # -- editing ---------------------------------------------------------
    def _on_return(self, _ev):
        line = self.text.get("insert linestart", "insert")
        stripped = line.strip()
        indent = split_indent(line)
        if not stripped:
            if indent >= INDENT:
                self.text.delete("insert linestart", "insert")
                self.text.insert("insert", " " * (indent - INDENT))
        else:
            self.text.insert("insert", "\n" + " " * indent)
            head = stripped.split(" ", 1)[0].rstrip(":")
            if head in BLOCK_HEADS or stripped.endswith(":"):
                self.text.insert("insert", " " * INDENT)
        self.text.see("insert")
        self._touch()
        return "break"

    def _on_tab(self, ev):
        self.indent_region(-1 if (ev.state & 0x1) else 1)
        return "break"

    def indent_region(self, direction: int) -> None:
        try:
            first = int(self.text.index("sel.first").split(".")[0])
            last = int(self.text.index("sel.last").split(".")[0])
        except tk.TclError:
            first = last = int(self.text.index("insert").split(".")[0])
        for ln in range(first, last + 1):
            if direction > 0:
                self.text.insert("%d.0" % ln, " " * INDENT)
            else:
                line = self.text.get("%d.0" % ln, "%d.0 lineend" % ln)
                cut = min(INDENT, split_indent(line))
                if cut:
                    self.text.delete("%d.0" % ln, "%d.0 +%dc" % (ln, cut))
        self._touch()

    def insert_block(self) -> None:
        self.text.insert("insert", "if \n" + " " * INDENT)
        self.text.mark_set("insert", "insert-1l lineend")
        self._touch()

    def select_all(self) -> None:
        self.text.tag_add("sel", "1.0", "end-1c")

    def _on_keyrelease(self, ev):
        if ev.keysym in ("Left", "Right", "Up", "Down", "Home", "End", "Prior", "Next"):
            self._on_cursor()
            return None
        self._touch()
        return None

    def _touch(self) -> None:
        if not self.dirty:
            self.dirty = True
            self.set_title()
        self._schedule_highlight()
        self._schedule_gutter()
        self._update_status()

    # -- syntax highlight ------------------------------------------------
    def _schedule_highlight(self) -> None:
        if self._hl_job is not None:
            try:
                self.after_cancel(self._hl_job)
            except tk.TclError:
                pass
        self._hl_job = self.after(70, self._highlight)

    def _highlight(self) -> None:
        self._hl_job = None
        try:
            for tag in ("kw", "head", "str", "com", "num", "builtin"):
                self.text.tag_remove(tag, "1.0", "end")
            src = self.text.get("1.0", "end-1c")
        except tk.TclError:
            return
        if len(src) > 400000:
            return
        for ln, line in enumerate(src.split("\n"), 1):
            if not line:
                continue
            for m in TOKEN_RE.finditer(line):
                kind = m.lastgroup
                if kind == "name":
                    word = m.group()
                    if word in BLOCK_HEADS:
                        tag = "head"
                    elif word in KEYWORDS:
                        tag = "kw"
                    elif word in BUILTINS:
                        tag = "builtin"
                    else:
                        continue
                else:
                    tag = kind
                self.text.tag_add(tag, "%d.%d" % (ln, m.start()), "%d.%d" % (ln, m.end()))

    # -- gutter ----------------------------------------------------------
    def _schedule_gutter(self) -> None:
        if self._gutter_job is not None:
            try:
                self.after_cancel(self._gutter_job)
            except tk.TclError:
                pass
        self._gutter_job = self.after(40, self._redraw_gutter)

    def _yview(self, *args) -> None:
        self.text.yview(*args)
        self._schedule_gutter()

    def _on_yscroll(self, first, last) -> None:
        self.vsb.set(first, last)
        self._schedule_gutter()

    def _redraw_gutter(self) -> None:
        self._gutter_job = None
        t = self.shell.theme
        c = self.gutter
        try:
            c.delete("all")
            src = self.text.get("1.0", "end-1c")
        except tk.TclError:
            return
        lines = src.split("\n")
        digits = max(2, len(str(len(lines))))
        cw = max(5, self.gfont.measure("0"))
        num_w = digits * cw + 18
        total = num_w + 10 * 6
        try:
            if abs(int(float(c["width"])) - total) > 0:
                c.configure(width=total)
        except (tk.TclError, ValueError):
            pass
        height = c.winfo_height() or 400
        for ln in range(1, len(lines) + 1):
            info = self.text.dlineinfo("%d.0" % ln)
            if not info:
                continue
            _x, y, _w, hh, _base = info
            if y > height + hh or y + hh < 0:
                continue
            if ln == self.error_line:
                c.create_rectangle(0, y - 1, total, y + hh + 1, fill=t["errline"], outline="")
            if ln == self.cur_line:
                round_rect(c, num_w - 34, y + 2, num_w - 6, y + hh - 2, 5,
                           fill=t["btn_hover"], outline="")
            col = t["accent"] if ln == self.cur_line else t["gutter_fg"]
            c.create_text(num_w - 12, y + hh / 2.0, anchor="e", text=str(ln),
                          fill=col, font=self.gfont)
            lvl = split_indent(lines[ln - 1]) // INDENT
            for depth in range(1, min(lvl, 5) + 1):
                gx = num_w + (depth - 1) * 10 + 4
                c.create_line(gx, y + 1, gx, y + hh - 1, fill=t["guide"])
            head = lines[ln - 1].strip().split(" ", 1)[0].rstrip(":")
            if head in BLOCK_HEADS and lvl < 5:
                gx = num_w + lvl * 10 + 4
                c.create_line(gx, y + hh - 5, gx + 7, y + hh - 5,
                              fill=t["guide_head"], width=2)

    # -- files -----------------------------------------------------------
    def load(self, path: str) -> None:
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as f:
                data = f.read()
        except OSError as exc:
            messagebox.showerror("Impor Mini IDE", str(exc), parent=self)
            return
        self.path = path
        self.text.delete("1.0", "end")
        self.text.insert("1.0", data)
        self.dirty = False
        self.error_line = 0
        self.set_title()
        self._highlight()
        self._schedule_gutter()
        self._on_cursor()

    def open_dialog(self) -> None:
        path = filedialog.askopenfilename(
            title="Open Impor file",
            filetypes=[("Impor source", "*.impor"), ("All files", "*.*")],
            initialdir=os.path.dirname(self.path) if self.path else HERE,
        )
        if path:
            self.load(path)

    def save(self, as_new: bool = False) -> bool:
        path = self.path
        if as_new or not path:
            path = filedialog.asksaveasfilename(
                title="Save Impor file", defaultextension=".impor",
                filetypes=[("Impor source", "*.impor"), ("All files", "*.*")],
                initialdir=os.path.dirname(self.path) if self.path else HERE,
                initialfile=os.path.basename(self.path) if self.path else "untitled.impor",
            )
            if not path:
                return False
        try:
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(self.text.get("1.0", "end-1c"))
        except OSError as exc:
            messagebox.showerror("Impor Mini IDE", str(exc), parent=self)
            return False
        self.path = path
        self.dirty = False
        self.set_title()
        self._update_status()
        return True

    def close(self) -> None:
        if self.dirty:
            if not messagebox.askokcancel(
                "Impor Mini IDE", "Discard unsaved changes?", parent=self
            ):
                return
        try:
            self.shell.editors.remove(self)
        except ValueError:
            pass
        self.destroy()

    # -- run -------------------------------------------------------------
    def mark_error(self, line: int) -> None:
        self.text.tag_remove("errline", "1.0", "end")
        self.error_line = int(line or 0)
        if self.error_line:
            try:
                self.text.tag_add("errline", "%d.0" % self.error_line,
                                  "%d.0 lineend+1c" % self.error_line)
                self.text.see("%d.0" % self.error_line)
            except tk.TclError:
                pass
        self._schedule_gutter()

    def clear_error(self) -> None:
        self.mark_error(0)

    def run(self) -> None:
        src = self.text.get("1.0", "end-1c")
        self.clear_error()
        self.shell.run_source(src, self.path or "<editor>", prompt_after=True, fresh=True)
        self.shell.lift()

    def _need_file(self) -> str:
        if not self.path:
            if not messagebox.askyesno(
                "Impor Mini IDE",
                "This buffer has no file yet. Save it first so lint / build can read it?",
                parent=self,
            ):
                return ""
            if not self.save():
                return ""
        return self.path or ""

    def lint(self) -> None:
        path = self._need_file()
        if not path:
            return
        if not self.save():
            return
        self.spawn([sys.executable, "-m", "impor", "lint", path, "--style"],
                   os.path.dirname(path), "lint --style")

    def build(self) -> None:
        path = self._need_file()
        if not path:
            return
        if not self.save():
            return
        out = os.path.join(os.path.dirname(path),
                           os.path.splitext(os.path.basename(path))[0] + ".exe")
        self.spawn([sys.executable, "-m", "impor", "build", path, "-o", out],
                   os.path.dirname(path), "build (C backend)")

    def spawn(self, cmd: list[str], cwd: str, title: str) -> None:
        shell = self.shell
        if shell.busy:
            shell.write("-- still running, wait a moment --\n", "note")
            return
        shell._drop_prompt()
        shell.busy = True
        shell._set_status("\u25b6 %s%s..." % (title, SEP))
        shell.write("\u25b6 %s\n" % title, "note")

        def work() -> None:
            flags = 0x08000000 if os.name == "nt" else 0  # CREATE_NO_WINDOW
            env = dict(os.environ)
            env["PYTHONIOENCODING"] = "utf-8"
            env["PYTHONUTF8"] = "1"
            env["IMPOR_LANG"] = impor_lang.current()
            try:
                proc = subprocess.Popen(
                    cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    env=env, creationflags=flags, text=True,
                    encoding="utf-8", errors="replace",
                )
            except Exception as exc:
                shell.q.put(("err", "cannot start: %s: %s\n" % (type(exc).__name__, exc), 0))
                shell.q.put(("done", 0.0, True))
                return
            start = time.perf_counter()
            for line in proc.stdout:
                shell.q.put(("out", line))
            code = proc.wait()
            shell.q.put(("note", "-- %s: exit code %d --\n" % (title, code)))
            shell.q.put(("done", time.perf_counter() - start, True))

        threading.Thread(target=work, daemon=True).start()


# ---------------------------------------------------------------- help
def show_syntax_ref(parent) -> None:
    try:
        from impor.syntax_ref import format_entry, names
    except Exception as exc:
        messagebox.showerror("Impor Mini IDE", "syntax_ref unavailable: %s" % exc, parent=parent)
        return
    shell = parent if isinstance(parent, Shell) else parent.shell
    t = shell.theme
    win = tk.Toplevel(parent)
    win.title("Impor Syntax Reference")
    win.geometry("840x620")
    win.configure(bg=t["bg"])

    top = tk.Frame(win, bg=t["chrome"], height=40)
    top.pack(fill="x")
    tk.Label(top, text="Search", bg=t["chrome"], fg=t["muted"], font=shell.ui_font,
             padx=12).pack(side="left", pady=10)
    entry = tk.Entry(top, bd=0, highlightthickness=1, font=shell.ui_font,
                     bg=t["bg"], fg=t["fg"], insertbackground=t["accent"],
                     highlightbackground=t["chrome_border"], highlightcolor=t["accent"])
    entry.pack(side="left", fill="x", expand=True, padx=(0, 12), pady=8)
    hline(win, t["chrome_border"])

    body = tk.Text(win, wrap="word", bd=0, highlightthickness=0,
                   bg=t["bg"], fg=t["fg"], insertbackground=t["accent"],
                   padx=18, pady=14, font=tkfont.Font(family=shell.mono, size=11),
                   spacing1=1, spacing3=1)
    sb = ttk.Scrollbar(win, orient="vertical", command=body.yview,
                       style="Impor.Vertical.TScrollbar")
    body.configure(yscrollcommand=sb.set)
    sb.pack(side="right", fill="y")
    body.pack(fill="both", expand=True, padx=12, pady=10)
    body.tag_configure("name", foreground=t["accent"],
                       font=tkfont.Font(family=shell.mono, size=12, weight="bold"))

    all_names = names()

    def refresh(_ev=None) -> None:
        q = entry.get().strip().lower()
        hits = [n for n in all_names if q in n.lower()] or all_names[:40]
        body.configure(state="normal")
        body.delete("1.0", "end")
        for n in hits[:60]:
            text = (format_entry(n) or "").rstrip("\n")
            body.insert("end", text + "\n")
            body.tag_add("name", "end-2l linestart", "end-2l lineend")
            body.insert("end", "\u2500" * 40 + "\n\n")
        body.configure(state="disabled")

    entry.bind("<KeyRelease>", refresh)
    entry.bind("<Return>", refresh)
    win.bind("<Escape>", lambda e: win.destroy())
    refresh()
    entry.focus_set()


# ---------------------------------------------------------------- main
def main() -> int:
    if _FATAL:
        root = tk.Tk()
        root.withdraw()
        messagebox.showerror(
            "Impor Mini IDE",
            "Cannot import the Impor runtime.\n\n%s\n\n"
            "Keep ImporMiniIDE.py inside the Impor tree, next to the impor package." % _FATAL,
        )
        return 1

    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        return selftest()

    app = Shell()
    if args:
        app.open_path(args[0])
    app.mainloop()
    return 0


def selftest() -> int:
    """Drive the real widgets without a human: used by the build check."""
    app = Shell()
    app.withdraw()
    app.update()

    app.run_source('print("hello from impor")\nvar n = 6 * 7\nprint(n)', "<selftest>")
    deadline = time.time() + 20
    while app.busy and time.time() < deadline:
        app.update()
        time.sleep(0.01)
    app.update()
    shell_text = app.text.get("1.0", "end-1c")

    ed = app.new_file()
    ed.text.insert("1.0", 'if 1 > 0\n    print("block")\n')
    ed._touch()
    app.update()
    ed._highlight()
    ed._redraw_gutter()
    app.update()
    ok_editor = ed.text.get("1.0", "end-1c").count("print") == 1
    ed.dirty = False
    ed.destroy()
    app.update()
    app.destroy()

    print("---- shell ----")
    print(shell_text.rstrip())
    print("---- checks ----")
    print("print output   :", "hello from impor" in shell_text)
    print("arithmetic     :", "42" in shell_text)
    print("editor usable  :", ok_editor)
    ok = ("hello from impor" in shell_text) and ("42" in shell_text) and ok_editor
    print("RESULT         :", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
