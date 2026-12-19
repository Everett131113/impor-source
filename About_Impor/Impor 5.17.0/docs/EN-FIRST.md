# English-first policy

Status: **in force from 2026-12-14**. Supersedes the previous Chinese-first default.

## The rule

1. **English is the source of truth** for every user-facing surface: README, CLI, diagnostics, docs, site, playground, editor UI, templates, release notes.
2. **Chinese is a translation**, kept in parallel files (`README.zh-CN.md`, `*.<name>.zh-CN.md`) or in `impor/locales/zh_*.json`. It is never the place where new text is authored.
3. **No new Chinese string literal** in `impor/cli.py`, `impor/errors.py`, `impor/diagnostics.py`, `impor/editor*.py` or `launcher/*.impor` unless the same edit adds its English entry. A Chinese-only string is a bug.
4. **File naming**: `README.md` is English. `README.zh-CN.md` is Chinese. New public docs get English filenames; the Chinese translation appends `.zh-CN.md`.
5. **Do not translate history.** Release notes before 5.17 stay as written; only the surfaces a new user touches are migrated.

## What changed today

- `README.md` is now the English version (`README.zh-CN.md` is the Chinese one; the old `README.en.md` name is gone).
- `impor/lang.py` (new): one dependency-free switch, default `en`, `--lang` / `IMPOR_LANG`.
- `impor/messages.py` (new): message catalog and translator for the error path.
- `impor/errors.py`, `impor/diagnostics.py`: English hints, labels, why/fix, code titles.
- `impor/cli.py`: English `USAGE_EN`, `--lang`, English `version` and `check` output.
- `impor/fmt.py`, `impor/i18n.py`: translated `fmt` lines and whole-sentence UI entries.
- `impor/i18n.py`: default language `EN`; unknown language values fall back to `EN`.
- `impor/editor.py`: a fresh profile starts in English (`cfg["language"]` explicit choice still wins).
- Backups of the four touched files: `_backup_en_first_20261214/`.
- Audit tool: `tools/en_first_audit.py`; baseline: `docs/en-first-baseline.json`.

## Baseline, 2026-12-14

CJK characters on user-facing surfaces, before migration (this counts *all* Chinese, including the intentional `zh-CN` translations, so it is an upper bound):

| Area | Files with CJK | CJK chars | CJK lines |
| --- | --- | --- | --- |
| docs | 188 | 212,519 | 12,932 |
| site | 10 | 56,022 | 632 |
| playground / examples | 117 | 49,316 | 4,101 |
| readme | 4 | 24,360 | 849 |
| cli | 6 | 18,237 | 1,488 |
| apps | 57 | 12,959 | 1,143 |
| editor | 5 | 12,534 | 1,337 |
| stdlib | 60 | 12,212 | 925 |
| compiler | 6 | 11,491 | 792 |
| tools | 28 | 9,127 | 655 |
| **total** | | **418,796** | |

Snapshot: 2026-12-14 14:32, after the README swap. `README.md` itself is down to 339 CJK characters (the language switch, a few Chinese file names such as `开始这里.bat`, and links to Chinese-named docs).

Re-run: `python tools/en_first_audit.py --json`

## Known architectural issue

The current `i18n.py` works **backwards**: source strings are Chinese, and `en_us.json` maps them to English at runtime. With `EN` as default, any missing key or unmapped phrase leaks Chinese into the UI. That is acceptable as a transition, not as the destination.

Target architecture: English source strings; `zh_cn.json` / `zh_tw.json` map English → Chinese. Migration is incremental: every string you touch moves to English, and a missing Chinese key shows English (graceful degradation) instead of the reverse.

## Migration order

**P0 — a stranger's first ten minutes**
1. `README.md` first screen (done) and the "Who this is for / not for" block (done).
2. `impor --help`, `impor version`, `impor new` template: currently 9,960 CJK chars in `impor/cli.py` plus 3,508 in `launcher/impor_cli.impor`.
3. Top 20 error codes in `impor/diagnostics.py` (4,022 CJK chars) and their `docs/errors.md` entries.

**P1 — the first hour**
4. `docs/快速上手` → `docs/quickstart.md`; `docs/语言规范` → `docs/spec.md`; `docs/新手教程` → `docs/tutorial.md`.
5. `docs/errors.md`, `docs/CAPABILITIES.md`, `docs/compare.md`, `docs/claims.md` (already partly English).
6. Playground: every demo's comments and printed output (117 files, 49,316 CJK chars).

**P2 — credibility**
7. `site/` (56,022 CJK chars — the single biggest block).
8. `apps/*/README.md` (57 files).
9. Editor UI strings, `std/` module doc comments, compiler diagnostics.

**P3 — frozen**
10. Historical release notes, meeting notes, internal postmortems. Do not translate; do not count them as blockers.

## Definition of done

- P0: a new user on a clean machine sees **zero Chinese** from `README` → install → `impor --help` → first error message.
- P1: a developer can read the quickstart, spec and tutorial in English without opening a Chinese page.
- P2: the website and every shipped app README are English; Chinese is one click away.
- Gate: `tools/en_first_audit.py` reports **0 CJK chars** on the P0 file list. Until then, report the number weekly and require it to fall.

## Review checklist for every PR

- [ ] New user-facing text is English.
- [ ] If Chinese is needed, it is in a `.zh-CN.md` file or `zh_*.json`, not inline.
- [ ] `python tools/en_first_audit.py` shows the touched area did not increase.

## Diagnostics and interface language (implemented 2026-12-14)

### One switch, two faces

| Layer | Module | Default | Switch |
| --- | --- | --- | --- |
| CLI / diagnostics | `impor/lang.py` | `en` | `--lang en\|zh`, `IMPOR_LANG=zh` |
| Editor UI | `impor/i18n.py` | `en` (fresh profile) | Language button / config `language` |
| Docs | `README.md` | English | `README.zh-CN.md` |

`impor/lang.py` is dependency-free: lexer, parser and errors can import it without
cycles. `--lang` is stripped from argv before dispatch and only affects human text;
keywords, error codes and file formats never change.

### Diagnostics: English is a rendering layer, not 1,500 rewrites

`impor/diagnostics.py` now carries two knowledge bases with identical patterns:
`_RULES` (Chinese) and `_RULES_EN` (English), plus `SYNTAX_CODES_EN`,
`ERROR_TITLES_EN`, `KIND_EN`, `_ISSUE_FIX_EN`. `explain()`, `code_info()`,
`issue_fix()` and `render_diagnostic()` pick one by `lang.is_en()`.

Error **messages** are translated at the single choke point `impor/messages.py`:

- `_EXACT` — 35 long explanatory sentences (recursion depth, yield limit, defer rules…).
- `_TEMPLATES` — 10 sentence forms assembled from fragments (`函数需要 2 个参数，给了 3 个`).
- `_PHRASES` — 161 fragments, longest match first. Chinese has no spacing, so
  English fragments carry their own spaces; quoted spans (`'x'`, `` `def` ``) are
  never translated because they are user data.

Coverage today: **90 of 115** `raise` sites (78%) produce a fully English message.
The rest are rare builtin/runtime messages (`ord`, `chr`, `div`, JSON parse).

**No half-Chinese output**: if a message still contains CJK after translation, the
renderer drops the detail line and shows `Error code + Why + Fix` instead. A
foreign user never sees a mixed sentence; the cost is a shorter message for the
few untranslated paths.

Example (English default, no configuration):

```
impor: Runtime error: line 1, col 7: NameError: variable y is not defined [E1008]
 1 │ print(y)
 Why: Impor has no implicit globals: a name must be declared with var / const / def / import before use.
 Fix: Declare it first (`var x = ...`) or import it; also check spelling and case.
```

Chinese is one flag away and renders exactly as before:

```
impor --lang zh app.impor
```

### The native fast path

`impor run` normally compiles the script to a native exe; that exe prints its own
Chinese diagnostic block from `impor/c_runtime.c`. In English mode `_native_run`
captures stderr, parses the block (`运行错误: 第N行: Type: msg [E100x]`), translates
the message and re-renders it with the Python tables above. Limitations:

- Errors without an `[Exxxx]` code fall through untranslated (rare).
- The caret width is approximate (the C block's column is not parsed).

`--lang zh` keeps the native block byte-for-byte, so Chinese users lose nothing.

### Editor

Default is English; the Language button switches to `zh_cn` / `zh_tw` live.
`i18n.tr()` is exact → template → longest phrase, so a missing entry can produce
mixed text (`已Save`). Fixed by adding whole-sentence entries to `_OVERRIDES[EN]`:
`已保存`, `退出码 %d`, `运行错误`, `解析失败`, `头部格式错误`, `底层异常`,
`编辑器冒烟`, `正在装载诊断知识库…`, `· 流式`, `正在运行`, `已停止`.

### Still Chinese by design or by backlog

- `impor/cli.py` docstring, `SUBCOMMAND_HELP`, and per-command usage strings
  (~470 literals). `--help` has an English `USAGE_EN`; subcommand help does not yet.
- `docs/errors.md` and the other 188 doc files (212k CJK chars).
- The 25 remaining `raise` messages and `builtins.py` (199 literals).
- `launcher/impor_cli.impor` usage text (the native launcher prints
  `impor: 缺少脚本文件` before Python starts; changing it requires rebuilding
  `impor_native.exe`).
- **Standalone exes built by `impor build` still print Chinese runtime
  diagnostics.** They do not run under `impor run`, so the stderr re-render does
  not apply. Fixing this means adding an English table and a `getenv("IMPOR_LANG")`
  switch inside `impor/c_runtime.c` — the next P0 item for the delivery story.
- `docs/errors.md#E1008` anchors are linked from English output today and still
  resolve to Chinese pages — P1.

### Counting rule

Do not use raw CJK counts to judge diagnostics: the Chinese knowledge base is
intentional and must stay. The metric that matters is **messages rendered in
English mode that still contain CJK**, which is now structurally zero because the
renderer suppresses them. The second metric is catalog coverage (78% and rising).
- [ ] No `README.en.md` references remain (the canonical name is `README.md`).

## Layout: sizing follows the active language (2026-12-14, later same day)

Symptom reported by the author: after switching language the top-right toolbar
and the bottom status bar looked like one solid blob. Cause was **fixed pixel
widths** set for Chinese labels (`ButtonBar.add(..., width=84)`, `FlatButton(...,
width=64)`). The text was retranslated, the box was not, so English ran out of
its rounded rectangle and collapsed into its neighbour.

Fix, applied at the widget layer rather than at 70 call sites:

- `FlatButton` and `ButtonBar._measure` now treat the `width` argument as a
  **minimum**, and size to `btn_font().measure(label) + padx * 2`. Chinese keeps
  its original proportions; English grows to fit.
- The six right-hand toolbar buttons no longer pass fixed widths at all.
- Status bar: `错误 0   警告 0` used to be one label with three spaces. It is now
  two labels with a real separator, and English reads `Errors 0 | Warnings 0`
  (plural form is chosen in `PanelsMixin._problem_texts`, not by the phrase
  table, which cannot see the count).
- Index status is localized where the number is formatted: `索引 24746 符号`
  became `24,746 symbols` in English instead of the half-translated
  `Index 24746 Symbol`.
- `set_language()` re-runs `_refresh_problems()` and `_set_index_status()`,
  because those two strings are composed at runtime and are invisible to
  `i18n.retranslate()`.
- `⌘ 命令面板` in `locales/en_us.json` was `⌘ Command Panel`, inconsistent with
  the palette title; now `⌘ Command Palette`.
