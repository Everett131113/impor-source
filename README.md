# Impor (I++)

**Author: [Everett131113](https://github.com/Everett131113)** · Website [everett131113.github.io](https://everett131113.github.io) · © 2026 Everett131113

> Impor (I++) was designed and written by Everett131113, working alone, starting 2026. The original source of truth is [github.com/Everett131113/Impor](https://github.com/Everett131113/Impor). Any repository, site or person claiming authorship without a verifiable commit history predating 2026-11-15 is not the author.

> English | [中文](README.zh-CN.md)

> **The whole language fits in 10,031 bytes** — shorter than one Python module's docstring, and short enough for a model to read in full before it writes its first line.

**Impor** (pronounced "I++") is a general-purpose scripting language with one structural property the big languages cannot copy: *it is small enough to be held entirely in an AI's context.*

| | |
| --- | --- |
| Specification | **10,031 bytes** · 55 keywords · lambda and closures work; no decorators, async or comprehensions |
| Conformance | **157 / 157** cases, one command (`impor test`) |
| Delivery | `impor build x.impor` → **276 ms** → **one exe**; no Python and no compiler on the target machine |

One line a stranger can repeat: **a language small enough to paste into an AI.**

### 30 seconds

```powershell
impor run hello.impor                  # run a script
impor build hello.impor -o tool.exe    # a single exe that runs on a machine with nothing installed
impor test                             # 157 conformance cases
```

### What it is not

- **Not a Python replacement.** No four-million-package ecosystem, and no plan to grow one.
- **Not "a faster C".** The target is *fast enough and always budgetable*, not peak throughput.
- **Not a toy.** 157 conformance cases, byte-identical across interpreter, C backend and self-hosting compiler.

---

## Positioning, in the long form

> CI results and screenshots are in the "CI evidence" section below. The repository is currently **private**, so shields / GitHub badges would 404 for outside visitors and are therefore not placed on the first screen.

**Impor** (pronounced "I++") is a complete, self-made programming language: lexer, parser, AST, tree-walking interpreter, an Impor→Python transpiler, a C backend, a WASM backend, **its own bytecode VM (NVM)**, **a textbook optimizing compiler (OPTC, register-based)**, **a fully self-contained native x64 AOT backend (Native64: hand-emitted machine code + PE32+)**, an interactive REPL, a CLI toolchain, and a GUI editor with syntax highlighting.

Version: **5.17**. Host: **internal tooling for large software organizations, and code that must not leave the building.**

That host decides everything else. Impor is aimed at the layer where Python, C, Rust and Go are each a bad fit:

- a locked-down Windows machine with no Python, no Node, no package manager and no network;
- a one-file tool that is copied in, run, and deleted;
- an internal script whose source must not ship with the binary;
- a build step that must finish in milliseconds, not minutes, and a toolchain small enough for one team to audit.

What that requires: a single-file `.exe`, zero runtime, zero installer, zero telemetry, a compiler small enough to read, deterministic startup, and a delivery mode that leaves no plaintext source behind.

**Who this is for** — platform and tooling teams inside large companies; anyone shipping internal automation into air-gapped or locked-down machines; vendors delivering code whose logic must stay confidential.

**Who this is not for** — teams that need Python's library ecosystem, kernel or driver work, high-concurrency services, or a language for their main product. Those have better answers, and this README says so on purpose.

**Dimensions it deliberately does not compete on** (stated here so nobody mistakes it for a Rust / Go / Java contender):

| Dimension | Current state | Why not competing |
| --- | --- | --- |
| Ecosystem | 49 bundled `std` modules + 4 hand-written native bindings (http / image / sqlite3 / zlib) | The package manager only handles local and git sources; one person's time is not a community's throughput |
| Type-system strictness | Gradual typing: only annotated code is checked, WARN by default, `--strict-types` for ERROR | The "runs without annotations" looseness is intentional; full inference / subtyping would be another project |
| Backend depth | C backend (gcc/tcc) + WASM + own bytecode NVM + **register-based optimizing compiler OPTC** + **self-contained native x64 AOT Native64** (hand-written machine code + PE32+/ELF64, zero external toolchain) | It already emits native machine code and double-clickable exes; since 5.7.0 it covers float SSE2/dtoa, heap containers with GC, stack arguments, for-in, debug line numbers and generic monomorphization, while still cleanly rejecting closures/class/try outside its subset |
| Performance ceiling | fib(28) on par with hand-written C (20.4 / 19.9 ms); 1e8 loop 1.55× (with per-op E1012 checks) | Per-op overflow checking itself costs ~25 ms per 1e8 ops, so 1.2× is physically out of reach; C-level speed requires `--no-int-ck` |
| **Where it does compete** | Build and startup speed, diagnostic quality (position + why + fix + doc link), portable delivery (unzip and run, single-file exe), three-way agreement (interpreter / C backend / IR→C byte-for-byte), self-hosting (A→B→C→D byte-identical) | |

Every claim above is backed by a command; "which backend supports what" is generated by measurement: [`docs/能力矩阵.md`](docs/能力矩阵.md) (`python tools/support_matrix.py`, with `--check` enforcing "no new inconsistencies beyond known gaps"). The known gaps remain: the C backend rejects `import` at compile time; `imporc` is a procedural subset and its mapping table lacks the `|>` pipe and some newer builtins (it errors out loudly rather than silently changing semantics); brace normalization only accepts `{` at end of line and `}` at start of line, so multiple statements on one line are still unsupported.

The core change in 4.0: **one spelling only + self-proving acceptance**. Twelve classes of legacy-compatible spellings were physically deleted from lexer/parser (`func` / `loop` / `let/local` / parenthesis-free `print` / `:=` / `++/--` / `&& || !` / `<>` / `then` / `unless` / `for each|of` / `1..n` / C-style `for` / `do..until`); writing them now yields `E2002`. `check-fmt` became a filesystem scan that no longer depends on Git. The version, keywords, builtins, error codes and format-gate numbers on the README's first screen are computed from files inside the release package by `verify_claims.py`, not typed by hand. `func` is now zero in the source tree, and `KEYWORDS` went 58 → 55.

**v4.1 revision (workspace, unreleased)** — two things were closed by measurement, not by softening wording:

① `exception` / `raise` / typed `catch T e` / index-out-of-range and divide-by-zero: the C backend now matches the interpreter byte for byte.

② `impor build` uses the numeric fast path by default: fib(28) on this machine went **interpreter 292 ms → full `Val` backend 456 ms → default build 42 ms**, with 64-bit overflow checking on the fast path (out-of-range exits with an error instead of silently wrapping); use `--no-fast` for arbitrary precision.

③ Counting loops entered the fast path too (patch4): `for i in range(1000000)` used to silently fall back to the full `Val` backend; now `cfast` emits a plain C `for` and the bound of `range(N)` is evaluated once. Measured (this machine, process startup included, best of 7): **fib(25) 24.8 ms / 1M-iteration loop 34.0 ms**, against 287 ms / 2139 ms for the same script under the interpreter. See [`docs/性能报告-v6.3.md`](docs/性能报告-v6.3.md).

④ Default compiler switched to `gcc -O2` (patch5): `impor build --cc auto|tcc|gcc`; `auto` prefers gcc when an x86_64 gcc exists. Measured: `fib(25)` **21.5 ms**, 1M loop **20.7 ms**, 1M float loop **22.9 ms**, against hand-written C at 19.6 / 19.2 ms; the full `Val` backend with `--no-fast` dropped from tcc's 473–712 ms to **82.9 ms** for fib(28) (interpreter 301 ms). `range(A,B,STEP)`, multi-argument `print` and `double` floats all entered the fast path. See [`docs/性能报告-v6.4.md`](docs/性能报告-v6.4.md).

⑤ `impor run` got a C-level path too (patch6): `impor run --native x.impor` compiles to a native artifact first and then executes it (cached by source fingerprint, falling back to the interpreter outside the subset); `impor.bat` now has a native launcher `impor-fast.exe` that executes the cached artifact directly. Measured: `impor <script>` 1M loop **39.7 ms**, `fib(25)` **38.1 ms** (C: 16.7 / 16.5 ms; built artifact: 16.3 / 16.9 ms). The pure-Python interpreter body stays at 176.8 / 2061 ms — that is the floor of CPython startup plus AST walking, not something to optimize.

⑥ `run` is native by default and the launcher uses a DLL (patch7): `impor run` no longer needs `--native`; it compiles and caches the artifact unless `--no-native` or `IMPOR_RUN_NATIVE=0` is given, taking the 1M loop from **2132 → 207 ms**. `impor build --dll` produces a launcher-only DLL, and `impor-fast.exe` calls `impor_entry` via `LoadLibrary` **in-process** instead of spawning a second process, taking `impor <script>` from **38.1/39.7 → 25.1/25.6 ms** (process creation floor is 18.6 ms). Two real defects were fixed on the way: hot runs paid an extra `gcc --version` (147 ms, which ate the whole P0 gain), and after the native-by-default switch the fast path silently allowed writes to `const`.

⑦ **Stability mode `--stable` (per-execution budget)**: `impor run --stable x.impor` applies five gates to one execution — 5M statements / 30 s wall clock / 768 MB RSS / 8192 KB output / 8M-element single allocation — and exits with `E1020`–`E1024` plus a line number and a fix when a gate trips. `--stable=strict` is the grading profile: 2M / 10 s / 256 MB / 1024 KB / 1M elements. Allocation is checked **before it happens** (`arrfill` / `list(n)` / `"x" * n` / `range` …), so the process never waits for system OOM; with the flag off, behavior is byte-identical to before. Cross-language measurement (same machine, external 10 s watchdog, five engines running the same five hostile scripts): Impor `--stable` gave **5/5 structured cut-offs, 0 hangs, 0 native crashes** (slowest 0.97 s); Python 1, Node 3 and C 2 cases could only be killed externally, and C also crashed natively on stack overflow and division by zero. The cost is roughly 1.2–1.4× slower on the same 200k-iteration load (measured twice) — a little speed traded for determinism, and not for free. `impor stability` is the local self-check (8/8 PASS). The boundary is explicit: failures are bounded, not eliminated; memory is RSS sampling, not a hard quota. See [`docs/稳定-4.0.md`](docs/稳定-4.0.md), [`docs/稳定性对照-4.0.md`](docs/稳定性对照-4.0.md).

⑧ **Daemon `impor serve` + full C backend takeover (patch8)**: `impor serve start --bg / status / stop / run` starts a resident process that executes one line of JSON per request, with three fallback tiers (DLL → full-backend exe → in-process interpreter). The 1M loop went **25.6 ms (launcher) → 4.79 ms per request (serve)** because fixed cost was amortized to zero; `impor-serve-client.exe -n N` fires N calls over one connection and reports the mean, which measures real successive calls. P3 is not a rewrite of the C core (a hand-written C bytecode VM measured 60× slower than compiled artifacts); it wires the existing `ctrans` full-`Val` backend into `run` and the launcher's fallback chain, so string/list/function/exception scripts no longer fall back to the interpreter: `g1` **8879 → 230 ms** (≈38×), launcher 31.6 ms, full backend 24/24 cross-checks (including float `%` and `repr`). Three real defects fixed: an infinite loop in the full backend on `range` step 0; loop-variable shadowing that made `print(i)` after the loop print `None`; and 726 ms per request in serve's full-backend tier (root cause: spawning a console child from a **console-less** parent forces a new ConHost — 643–763 ms measured — dropping to 75.7 ms with `CREATE_NO_WINDOW`). The cost, stated plainly: shortest float repr pulls in `strtod`, and static linking grew artifacts from 153,088 B to 255,488 B, so the exe-size promise moved from 160 KB to 320 KB, and later to 420 KB after measured 410.5 KB artifacts.

⑨ **Self-hosting compiler accepts brace blocks + four usability defects (patch8b)**: `imporc` used to report "unrecognized statement" on the closing `}` of every `if (x) { … }` / `def f(n) { … }`, while braces are the standard 4.0 spelling. The fix normalizes brace style to indentation style before lexing (indent = original line indent + opened brace depth × 4, **preserving the file's own indentation style**; pure-indentation files are returned untouched), and replaces 40 hard-coded diagnostic filenames with the real script name. Also fixed: `impor serve run <script>` documented but not recognized by the CLI (the argument loop ate the positional), `impor syntax` printing numbers that disagreed with the README (79+43=122 → **55 keywords + 101 builtins + 1 operator = 157**, aligned with `tools/api_baseline.json`, plus an alias for `%` and the dual keyword/builtin identity of `exit`), and the site page frozen at 3.2.3 (new `site/Impor官网-4.0.0.html`). Two silent release-chain bugs went too: the 8 MB stack patch in `build_with_python.py` / `selfhost_check.py` used `opt+0x30` for PE32+ (that is `SectionAlignment`, corrupting the executable header, surfacing as "not a valid application" / `Access is denied.`), now back to `opt+0x48`. Measured: 9 brace/indent cases pass (including `} else {` and comments inside blocks), pure-indent `fib(25)` regression unchanged, self-hosting A→B→C→D byte-identical, three-way conformance **100/100**.

## 3-minute quickstart (the stranger's path)

1. Unzip, double-click `开始这里.bat`, and you should see "你好，Impor".
2. Double-click `examples\quickstart\1-你好.bat` to run your first script.
3. Double-click `2-读文件.bat` / `3-调DLL.bat` to see file reading and a system DLL call.
4. No Python, no compiler, no third-party packages needed; if stuck, read `常见问题.txt`.
5. To write your own script: copy `hello.impor`, edit it, double-click the `.bat` with the same name.

Running straight from the repository (needs Python 3.9+):

```bash
python Impor.py run examples/quickstart/hello.impor
```

<!-- claims:start -->
**Claim fulfilment: 23/23 auto-verified (100%), plus 2 manual acceptance items pending.** Every claim is reproducible by a command; details in [`docs/claims.md`](docs/claims.md), source list in [`docs/claims.yaml`](docs/claims.yaml). CI runs `python tools/verify_claims.py --check`; any failure or number drift turns it red.

**Current build (computed by the script from files inside the release package): version 5.17 · keywords 55 · builtins 141 · standard-library modules 49 · error codes 30 · all `.impor` in the repo 282/282 passing (25 baseline/generated files skipped by rule).**
<!-- claims:end -->

### Embedding: run the logic you cannot trust, without replacing your stack

Your Java / TypeScript / Python service stays exactly as it is. One segment —
the user-submitted formula, the model-generated decision rule, the per-customer
threshold table — moves down into Impor, and comes back as a string plus a
**fixed-field error contract** instead of a stack trace.

```python
from impor_embed import ImporVM, ImporError      # 300 lines, stdlib ctypes only

vm = ImporVM(budget_ms=50)
vm.on_host_call(lambda name, arg: "yes" if arg in BLACKLIST else "no")
vm.load_file("rule.impor"); vm.run()

vm.call("judge", "A100,2,99.5")      # → "PASS 199.0"
```

Measured on this machine (Windows 11 / Ryzen 5 7520U, `imp_embed.dll` 10.5 MB):

| Path | Cost per call |
|---|---|
| In-process, C ABI direct | 3.4–5.0 µs |
| In-process, through Python ctypes | **23.5 µs** (5000 calls in 117.6 ms) |
| Subprocess (`imp.exe`) | 25–172 ms |

What you get back on failure is not text you have to parse by hand:

```json
{"ok": false, "kind": "ValueError", "code": "E1005", "line": 13,
 "message": "字符串不是合法整数（int）：`abc`",
 "why": "int() 只接受十进制整数写法；小数、科学计数法和单位都会失败。",
 "fix": "要取整先用 to_num() 再 int()，或去掉单位后缀。",
 "docs": "docs/errors.md#E1005"}
```

A `while i >= 0` submitted by a user is stopped at 50 ms with `StepLimit / E1020`
after 1,919,999 instructions — the host process stays alive. Runnable demo:
[`examples/embed/flask_untrusted/`](examples/embed/flask_untrusted/) (zero-dependency
`server_stdlib.py`, plus the same thing in Flask). Builder: `pwsh -File imporc_core\build_embed.ps1`
→ `build\imp_embed.dll`, with an export-symbol self-check at the end.

Honest limits, stated in the header rather than buried: **one VM per process, not
thread-safe, and not a sandbox** — the budget makes a runaway script interruptible,
it does not stop it from reading files. For real isolation use the subprocess
backend. Nor has this been benchmarked head-to-head against Lua, QuickJS or
Wasmtime, all of which are more mature at embedding; Impor's difference is the
error contract and auditable source, not raw speed.

### Three real projects (a stranger can run each one)

| Project | What it proves | Entry point |
|---|---|---|
| [`apps/impor_ssg`](apps/impor_ssg/README.md) | A full read-files → Markdown → template → write-HTML loop; the same source on interpreter and C backend | `python Impor.py run apps/impor_ssg/ssg.impor` |
| [`apps/impor_action`](apps/impor_action/README.md) | A zero-dependency GitHub Action written in Impor; no Python needed on the other machine | `apps\impor_action\impor_action.exe examples` |
| [`apps/impor_sqlite_report`](apps/impor_sqlite_report/README.md) | 100k-row CSV → SQLite → HTML report; peak memory and elapsed time measured and asserted by `python tools/verify_release.py --check app_sqlite` | `apps\impor_sqlite_report\report.exe` |

Each project ships its own README and reproduction command; `python tools/verify_release.py --check app_ssg / app_action / app_sqlite` rebuilds and asserts each of them, and all three are listed in `docs/claims.yaml`.

### The compiler as a portable artifact (v5.19)

The self-hosted compiler no longer needs the repository around it. One command
assembles a folder you can copy to any Windows machine:

```powershell
pwsh -File tools\pack_compiler.ps1 -Version 5.17.1
# → dist\Impor编译器-独立版-5.17.1.zip
```

Contents, and nothing else:

| File | Size | What it is |
|---|---|---|
| `imporc.exe` | 2.8 MB | the compiler (written in Impor, compiles itself) |
| `c_runtime.c` | 387 KB | the C runtime spliced into every product |
| `tcc\win32\` | 1.6 MB | bundled Tiny C Compiler 0.9.27 |
| `impor\std\` | 0.26 MB | standard library modules |
| `读我.txt` | — | usage notes in Chinese |

4.93 MB unpacked, **1.44 MB zipped**. On the target machine:

```
imporc.exe build hello.impor -o hello.exe
hello.exe
```

No installer, no Python, no .NET, no Visual Studio. The produced exe depends only
on `msvcrt.dll` and `kernel32.dll`, both shipped with Windows.

**Verified, not asserted.** `pack_compiler.ps1` refuses to emit a package unless it
has just compiled *and run* a hello program in an isolated directory with `PATH`
reduced to `%SystemRoot%\System32`. Measured on this machine:

| Scenario (plain PATH, no Python anywhere) | Result |
|---|---|
| Build hello inside the package folder | 396,288 bytes, prints `pack ok: 42` |
| `use std.text` / `use std.mathx` | `upper` / `trim` / `join` / `gcd` / `fact` all correct |
| Invoke the compiler from an unrelated directory | compiles and runs |
| Build a real 500-line tool | 647 ms → 629,248 bytes → produces the report |

Three limits stay on the record: artifacts dynamically link the system CRT (not
statically self-contained); `std` means the 60 modules inside the package; the
bundled tcc is 0.9.27 from 2013, so C support stops partway into C99.

### All gates in one command, with a hashed report you can quote

```powershell
pwsh -File tools\verify_all.ps1
```

Six gates in sequence — conformance suite, cross-backend parity (including the
whitelist-accounting verdict), error-code contract, JSON-AST vs source
equivalence, the self-hosting fixed point, and the generation ledger — then it writes
`_lab\evidence\report.md` and `report.json`: per-gate verdict, exit code and
wall time, the SHA-256 of every artifact, the current commit and the timestamp. Raw output of each gate stays in
`_lab\evidence\logs\`. The report carries a section **"what this report does not
cover"** (Linux, real network peers, fuzz, ASan), so nobody mistakes a green page
for an audit. A red gate makes a red report — the script does not soften it.

Measured on this machine: 6/6 green, 92.1 s total, conformance 171/171. The ledger head is
`AFDCE0B8…C205` (generation ⑮, 3,410,432 bytes); `tools\ledger_check.ps1` verifies it
against the actual seed, the rollback target, and "append-only" against git HEAD.

### It compiles itself to the same bytes (measured, one command)

"Written in Impor" is easy to say. Here is the check, runnable on any clone:

```powershell
pwsh -File tools\verify_bootstrap.ps1            # or add -CleanPath to hide python entirely
```

The compiler source is `bootstrap\imporc.impor`: **8,573 lines, 227 functions,
zero `import`** — lexer, parser, semantic checks, C code generation and runtime
injection, all in Impor. Feed it to the shipped `imporc.exe` and you get an
executable; feed that executable the same source and you get **the same bytes**:

| Generation | Built by | Size | SHA-256 |
|---|---|---|---|
| G0 (seed) | shipped in `impor\imporc.exe` | 2,899,456 | `776E9811…B4E6` |
| G1 | G0 compiles `imporc.impor` (1.9 s) | 2,899,456 | `776E9811…B4E6` |
| G2 | **G1** compiles `imporc.impor` (1.9 s) | 2,899,456 | `776E9811…B4E6` |

`G1 == G2` means the source and the compiler are self-consistent (a fixpoint).
`G0 == G1` is the stronger statement: **the seed already sits on that fixpoint**,
so there is no "old bootstrapper" hidden upstream. Byte equality alone would not
prove the compiler works — two broken compilers can also reproduce each other —
so the script finishes by compiling a real script with G2, running it, and
comparing the output.

Two honest bounds: the backend still calls **tcc** to turn generated C into an
exe (the front end is 100% Impor; replacing tcc is the next step), and
self-hosting cannot prove the absence of a deliberately planted backdoor — only
reading the source can. Details and the trust argument:
[`docs/自举.md`](docs/自举.md).

> On size: the **language artifact** is the single-file exe that `impor bench-spec` builds and prints; the **portable build** `ImporPortable.exe` bundles a Python runtime and a built-in tcc so you can `run` and `build` on Windows machines without Python or a compiler. They are not the same thing, and this README hard-codes neither number — measure with the tool after building.

> **Minimal C ABI acceptance**: `impor build --lib examples/c_abi/lib.impor -o lib.dll` produces `lib.dll + lib.h + lib.def`;
> link a C demo against it and you get `add(2, 3) = 5`. String returns are released with `impor_free_str()`. Full reproducible steps in `examples/c_abi/README.md`.
> For a 64-bit DLL use `impor build --lib --c-source ... -o out/` and compile with `build_msvc.bat` or `build_gcc.bat` (the bundled tcc only targets 32-bit).
> `lib.c` is pure library source with no `main`; loading a 32-bit library from `impor run` (64-bit Python) raises `FFIArchError` instead of masquerading as a signature mismatch.

## CI evidence (repository currently private)

The repository is **private**, so anonymous `api.github.com` calls and shields badges return 404 and cannot be verified externally. What follows are the runs the owner's account saw in Actions; screenshots are on file:

| Workflow | Run | Result |
|---|---|---|
| `ci.yml` | [#15](https://github.com/Everett131113/impor-lang/actions/runs/44418086033) | 4 jobs green (Windows py3.11 / py3.12 full, Ubuntu py3.11 / py3.12 smoke) |
| `c-abi-x64.yml` | [#15](https://github.com/Everett131113/impor-lang/actions/runs/44418085903) | MSVC x64 / GCC x64 / TCC win32 / GCC linux-arm64 all green |
| Previous baseline | [#14](https://github.com/Everett131113/impor-lang/actions/runs/44343129880) / [C ABI #14](https://github.com/Everett131113/impor-lang/actions/runs/44343130120) | both green (commit `aa78f10`) |

- CI #15: `docs/ci-2026-11-19-ci15.png`
- CI #14: `docs/ci-2026-11-19-ci14.png`
- C ABI four cells: `docs/ci-2026-11-19-cabi14.png`

> macOS arm64 / x64 cells live in `c-abi-macos.yml` and are triggered manually; this account's macOS runner quota is unavailable, so they are excluded from the push gate. Once the repository is public, badges and run pages become externally checkable evidence.

## Specifications (printed live by the tooling, never hard-coded)

| Metric | How to reproduce | Notes |
|---|---|---|
| Single-file size | `python Impor.py bench-spec examples/hello.impor --runs 30 --json` | The output contains the current build's size |
| Cold start | same as above | The output contains the mean of 30 runs |
| Runtime dependencies | same as above | No Python, no VC runtime, no third-party DLL |
| Callable from C | `impor build --lib examples/c_abi/lib.impor -o lib.dll` | Produces `.dll + .h + .def`; for x64 use `--c-source` and hand it to `cl` / `gcc -m64` |

This README deliberately does not copy those numbers: they change with every build, so copying them means going stale.

## Cross-language comparison (historical baseline, measured on 3.11)

The table below preserves a one-off 3.11 comparison as a historical record, not as a performance promise for 4.0.0. For numbers on your machine and build, run `python tools/compare.py --runs 30`, which writes `compare.local.json` / `docs/compare.local.md`.

| Language | Artifact | Counting basis | Method | Total time | Pure startup | Peak memory | Dependencies | Result |
|---|---|---|---:|---:|---:|---|---|
| **Impor 3.11** | **120.5 KB** · case_impor.exe | **executable artifact** | compiled | **21.44 ms** | **22.41 ms** | **6.0 MB** | **none** | OK |
| TCC-C | 2.5 KB · case_tcc.exe | executable artifact | compiled | 21.76 ms | 23.17 ms | 6.9 MB | none | OK |
| Lua 5.4 | 477.5 KB · lua.exe + lua54.dll | including runtime | script+runtime | 21.27 ms | 21.06 ms | 5.3 MB | lua.exe / lua54.dll | OK |
| Python 3.11 | 7.8 MB · PyInstaller onefile | including runtime (packed) | onefile | 1207.48 ms | 1232.31 ms | 9.7 MB | none (packed runtime) | OK |
| Go 1.23 | 1.9 MB · case_go.exe | executable artifact | compiled | 24.57 ms | 23.20 ms | 6.9 MB | none | OK |
| Node 22 | 76.8 MB · node.exe | including runtime | script+runtime | 120.02 ms | 114.22 ms | 29.4 MB | node.exe | OK |

**The conclusion is limited to what the data proves**: within the scripting / glue group (Lua / Python / Node), Impor is the only one that simultaneously achieves "hundreds-of-KB artifact + zero runtime dependency + directly loadable by a C host". TCC-C is smaller, but it *is* C, not a glue layer; Go has no dependencies but starts at 1.9 MB and does not export a C ABI by default. On startup alone, TCC-C / Lua / Go all sit on the same ~21–25 ms process floor as Impor, and Impor makes no claim to be faster there. TCC-C's 2.5 KB comes from tcc's tiny bundled CRT; MSVC-compiled code from the same source is usually 100 KB+.

**Size follows the compiler, so do not treat 120.5 KB as the current number**: that row is a 3.11 + bundled-tcc record. Measured on 4.3.2 (same source, `--no-cache`): `--cc tcc` about **126.5 KB**, default `--cc auto` (gcc -O2, statically linked `Val` runtime) about **248–306 KB** (a module-free hello is 248 KB; `std_demo` with 3 std modules is 305.5 KB). The size promise in `docs/claims.yaml` is **≤ 320 KB** (reset since patch8 to the real cost of gcc + static `strtod`); both figures are inside that line. For a minimal artifact, pass `--cc tcc` explicitly.

In the table, "total time" = startup + read JSON + sum + exit; "pure startup" = the same artifact on an empty path, measuring only the process floor. The `case` samples above and the `bench-spec` hello sample are different programs, so the two sets of numbers must not be compared digit by digit; for current 4.0.0 numbers, rerun `tools/compare.py` on the spot.

### Compute throughput: the C backend is not faster than the interpreter (measured on 3.13)

The table above measures only the process floor and cannot be used to infer compute performance. Here is a recursion test with `fib(28)`, same Windows x64 machine, 5 runs each, taking the stable value after the first cold start:

| Path | 5 runs (ms) | Notes |
|---|---:|---|
| Interpreter `impor run` | 301 / 301 / 330 / 330 / 331 | Includes Python process startup; tree walking + Python big integers |
| C backend `fib.exe` (bundled tcc) | 712 (cold) / 479 / 477 / 475 / 473 | Native exe, but the value model is `Val*` boxing + GC |
| C backend `fib.exe` (gcc -O2, default since patch5) | **82.9** (best of 5) | Same generated C; with a better compiler the boxed backend stops dragging |
| Numeric fast path `fib.exe` (gcc -O2) | **21.5** (`fib(25)`, including process startup) | `long long`, no boxing, overflow exits with an error |

**Conclusion (revised in patch5)**: the earlier "C backend is 40%–55% slower than the interpreter" was a result under the **bundled tcc** — tcc does not inline or optimize loops, and it dragged boxed code into being 8× slower. With `impor build` defaulting to **gcc -O2**, the full `Val` backend's `fib(28)` dropped from 473–712 ms to **82.9 ms** (3.6× faster than the interpreter), and a 1M-iteration accumulation loop takes **20.0 ms** (`--no-fast`, the same order as the fast path's 20.7 ms). The default fast path gives `fib(25)` **21.5 ms** and 1M loops **20.7 ms**, against hand-written C baselines of 19.6 / 19.2 ms. The trade-off: gcc artifacts start at 127 KB (statically linked runtime); for a tiny artifact use `--cc tcc`. See `docs/性能报告-v6.4.md`.

Reproduce with: `python Impor.py run _p0/fib.impor` and `python Impor.py build _p0/fib.impor -o _p0/fib.exe --no-cache` (the script prints a single `fib(28)`).

The code needed to load it from C is about 10 lines: `LoadLibrary` + `GetProcAddress("impor_add")` + call + `FreeLibrary`, see `examples/c_abi/README.md`. The full table and per-command details are in `docs/compare.md`, raw data in `compare.json`.

Reproduce (within 3 minutes; point whichever argument at whichever runtime is missing, and `pip install psutil` first):

```powershell
python tools/compare.py --runs 30            # only writes compare.local.json / docs/compare.local.md
python tools/compare.py --runs 30 --publish  # officially updates compare.json / docs/compare.md
```

> **Beginner tutorial**: docs/新手教程.md (from zero in 30 minutes; every example is actually run)

> **The header marker is now optional**: the `important<<DAY<<english("English"):` first line has not been mandatory since v2.3.1.
> When missing, the script runs normally with a single-line notice (templates still generate it by default).

> **Game example**: `python Impor.py run examples\snake.impor` runs Snake written in Impor
> (arrow keys to turn, R to restart, `--smoke` for a headless self-test).

> **First real user tool (3.6.15, still dogfooded in 3.6.16)**: `python Impor.py run apps\impor_focus\focus.impor`
> opens a focus timer; source and packaging notes in `apps/impor_focus/README.md`. It is not a demo — it is a
> 25/5-minute timer the author actually uses every day, with history stored in `%USERPROFILE%\.impor_focus\history.json`.

```
important<<DAY<<english("English"):
var name = "世界"
print("你好,", name)          // 你好, 世界
```

## Quick start

### Option 1: command line (no installation)

```powershell
cd ImporLang
python Impor.py run examples\hello.impor    # run a script (development)
python Impor.py repl                        # interactive interpreter
python Impor.py build examples\hello.impor -o hello.exe   # release: standalone exe (C backend)
python Impor.py build --lib examples\c_abi\lib.impor -o lib.dll  # release: C ABI library + .h
python Impor.py compile examples\fib.impor -o fib.py   # dev compatibility: Impor → Python (not a release path)
python fib.py                                # run the development transpile output
python Impor.py check examples\oop.impor    # syntax check only
python Impor.py run-dbg program.impor           # interactive CLI debugging (breakpoints/steps/stack/vars)
python Impor.py fmt program.impor               # format code (indent/spaces/line breaks)
python Impor.py check-fmt program.impor         # check formatting (for CI)
python Impor.py lint program.impor              # static checks (undefined/unused/dead code)
python Impor.py lsp                          # start the LSP language server (for VS Code)
python Impor.py list-modules                # list discoverable modules
python Impor.py check-imports program.impor     # static import checks (missing/circular)
python Impor.py new myprogram                 # scaffold a new script
python Impor.py version                      # version number
python Impor.py                              # no arguments: open the GUI editor
```

### Option 2: install as a system command (recommended)

```powershell
cd ImporLang
.\install.bat        # equivalent to pip install -e .
impor run hello.impor
impor repl
```

### Option 3: double-click on Windows

1. Double-click `Impor.py` to open the GUI editor;
2. Load a sample from the "Examples" menu and press "Run";
3. Supports syntax highlighting, line numbers, variable watch, sandbox, breakpoint debugging, and compile-to-Python.

### Option 4: Linux / macOS

```bash
# Prerequisite: Python ≥ 3.10 (bundled with macOS/Linux or installed via a package manager)
cd ImporLang
python3 -m pip install --user -e .        # installs the impor command (no root needed)
impor run examples/hello.impor
# The GUI editor depends on tkinter; in a headless environment just use the CLI
# If tkinter is missing: Debian/Ubuntu → sudo apt install python3-tk;
# official macOS Python → bundled; Homebrew python → brew install python-tk
python3 Impor.py repl
```

The `impor pkg` cache follows XDG on Linux/macOS (`$XDG_CACHE_HOME/impor/pkg`, default `~/.cache/impor/pkg`).

## Language features

| Category | Capability |
|---|---|
| Basics | Variables `var` / `set`, constants `true/false`, numbers, strings, `//`, `#`, `/* */` comments |
| Operators | Arithmetic, comparison, logical `and/or/not`, ternary `cond ? a : b`, compound assignment `+= -= *= /= %=` |
| Control flow | `if / elif / else`, `while`, `for in` (lists/range/strings), `break/continue` |
| Functions | `def` declarations, parameters, return values, closures, higher-order functions, `nonlocal` / `global` scoping |
| OOP | `class`, inheritance, `new`, `super()` chains, instance attributes, `set self.x = v` |
| Exceptions | Custom `exception`, `raise`, `try / catch / finally`, `catch err`, `catch Type err`, `catch Type, e`, exception chaining `raise Err("m", from old)` / `raise Err("m") from old`, `err.stack` carrying the call stack |
| Assertions (v2.8) | `assert expr`: a false condition throws `AssertionError` (catchable), used together with `impor test` |
| Diagnostics (v2.8) | Syntax/runtime errors print line and column + source line + a `^` caret; LSP diagnostics carry the same columns |
| Debugging | Breakpoints, stepping (in/over/out), call stack, locals inspection, CLI `impor run-dbg program.impor`, GUI debug panel (stack + locals), the `breakpoint()` builtin |
| Syntax extensions | Raw strings `r"..."` (escapes off), `match-case` pattern matching (literals / bindings / `_` wildcard), compound assignment extended to object attributes and subscripts |
| Toolchain | LSP server `impor lsp` (diagnostics/goto-definition/hover/document symbols, with a VS Code extension), `impor fmt` / `check-fmt`, `impor lint` (undefined/unused/dead code, suppressible with `# impor-lint-ignore`), `impor pkg` package manager (local/git sources, lock files, upgrade/remove, XDG cache) |
| Ergonomics | Optional header marker (missing only warns), compiled artifacts show source line numbers on errors (never leaking Python internals), `IMPOR_DEBUG=1` for the full internal stack |
| Containers | Lists, dictionaries, strings, with indexing and slicing `a[1:4]`, negative indices |
| Modules | `import mymod` / `import mymod as mm`, `from mymod import x as y`, `from .pkg import *` relative imports, `export` for private exports, directory packages `__pkg__.impor`, dotted `import pkg.sub`, cycle-safe caching, `reload()`, module metadata `__name__/__file__/__is_package__`, `impor.toml` project config, `import math` and other Python modules |
| Builtins | `print`, `input`, `len`, `type`, `to_num`, `to_str`, `randi`, string/array utilities |
| Game utilities | `vec2`, `rgb`, `clamp`, `lerp`, `remap`, `sign`, `distance`, `angle`, `shuffle`, `frame`, `fps` |
| System | `args()` command-line arguments, `exit`, `cls`, `wait/sleep`, file I/O, `watch`/`snapshot` monitoring, sandbox mode |
| Editor | Tk GUI editor (Code Studio): syntax highlighting, line numbers, run/clear, variable watch, breakpoints, samples and import/export; 3.1 added project-wide search / transactional batch replace, virtual scrolling for large files, dependency graph and offline audit, UIA semantic bridge, settings sync and plugin process isolation; 3.8 added multi-root workspaces, workspace trust, cross-root search, layout/session restore, plus an experimental standalone PyQt6 kernel 3.0 preview |

The header marker is **optional**: `important<<DAY<<english("English"):` is only a declaration line kept for old scripts; when it is absent the interpreter prints one notice and continues. Omitting it changes no semantics, and new scripts can leave it out entirely.

## Full grammar

See [docs/语言规范.md](docs/语言规范.md) (the current 4.0.0 grammar specification, matching the implementation).

## Directory layout

```
ImporLang/
├── Impor.py                 # GUI editor / CLI launcher (legacy-compatible entry point)
├── impor/
│   ├── lexer.py             # lexer
│   ├── ast_nodes.py         # AST node definitions
│   ├── parser.py            # recursive-descent parser
│   ├── interpreter.py       # tree-walking interpreter (module cache/packages/export/cyclic imports)
│   ├── builtins.py          # builtin function library (including reload)
│   ├── stdlib.py            # standard library whitelist
│   ├── config.py            # impor.toml project config
│   ├── transpiler.py        # Impor → Python compiler
│   ├── runtime.py           # Python runtime for transpiled output
│   ├── repl.py              # interactive interpreter
│   ├── analysis.py          # static analysis (symbol table + lint checks)
│   ├── fmt.py               # code formatter (impor fmt / check-fmt)
│   ├── lsp.py               # LSP language server (impor lsp)
│   ├── pkgmgr.py            # package manager (impor pkg)
│   ├── cli.py               # CLI entry point (including run-dbg/fmt/lint/lsp/pkg)
│   ├── editor.py            # Tk GUI editor
│   ├── __main__.py          # python -m impor entry point
│   └── __init__.py          # public API
├── vscode-impor/            # VS Code extension (syntax highlighting + LSP client)
├── examples/                # 60+ runnable examples (demo_01…demo_40 + hello/oop/game/stdlib …)
├── tests/                   # automated tests
├── docs/语言规范.md          # grammar specification
├── install.bat              # one-click installer
├── impor.bat                # CLI launcher (no install needed)
├── run_tests.py             # one-click test runner
└── pyproject.toml           # packaging config (pip install -e .)
```

## Tests

```powershell
cd ImporLang
python run_tests.py          # or: python -m unittest discover -s tests
```

**703 automated tests** covering lexer/parser/interpreter/transpiler/REPL/CLI/example regressions, and asserting that **the interpreter and compiled artifacts produce identical output**; module tests cover from-import/export/directory packages/relative imports/cyclic imports/reload/metadata/exceptions; P0 tests cover raw strings/match-case/exception chaining/extended compound assignment/attribute edge cases/breakpoints and stepping/CLI run-dbg; P1 tests cover formatting/static checks/LSP diagnostics and goto/package manager (install/uninstall/lock files/version constraints); the v2.8 tests cover assert agreement across backends, token columns, caret diagnostics, the `impor test` subcommand, and package dependency conflicts.

**5-minute stranger test** (the script is UTF-8 with BOM, runs on both Windows PowerShell 5.1 and PowerShell 7):

```powershell
powershell -ExecutionPolicy Bypass -File tools\five_minute_check.ps1
pwsh -File tools/five_minute_check.ps1
# On slow machines conformance samples 30 cases evenly; to run everything:
powershell -ExecutionPolicy Bypass -File tools\five_minute_check.ps1 -Full
```

Five steps by default: version / interpreter run / build an exe and run it without Python / the five-piece C ABI source bundle / conformance sampling. Measured on this machine: 31.01 s with Windows PowerShell 5.1, 29.58 s with pwsh, against a 300 s ceiling.

**Impor-level unit tests (current version)**: write `.impor` files whose names contain `test` under `tests/` (using `assert`), then run `impor test` to execute them and count passes/failures.

## Compiling to Python (transpile)

`impor compile` transpiles Impor source into equivalent Python source (functions, classes, inheritance, super, exceptions, closures and imports are all converted), which you can run directly or package:

```powershell
impor compile examples\fib.impor -o fib.py
python fib.py

# package as a standalone exe (requires PyInstaller)
impor compile examples\hello.impor -o hello.py --exe
```

## The C backend: no Python host (v2.13)

`impor build` runs the "Impor → C source → local C compiler" chain and produces a **genuinely standalone executable** that needs neither Python nor Impor itself to run.

```powershell
impor build examples\fib.impor          # produces fib.exe
impor build demo.impor -o game.exe       # specify the output name
impor build demo.impor --cc tcc          # force the bundled tcc (artifacts around 6.6 KB)
impor build demo.impor -O3               # set the optimization level
./game.exe                               # run it
```

- **Compiler (since patch5)**: default `--cc auto` — if an **x86_64 gcc** is found it uses `gcc -O2` (this machine: full backend `fib(28)` 82.9 ms, 1M loop 20.0 ms), otherwise it falls back to the bundled `impor/tcc/win32/tcc.exe`. `--cc tcc|gcc|clang|<path>` forces a choice and `IMPOR_BUILD_CC` changes the global default. gcc is invoked with `-std=gnu99` (TDM 4.8.1 defaults to gnu89) and statically links the runtime, so artifacts start at 127 KB.
- **Native numeric fast path (on by default)**: pure-integer scripts / integer loops / float scripts compile to unboxed C (`long long` / `double`), `for v in range(N|A,B|A,B,STEP)` is fully covered, and `print` accepts mixed argument lists. `fib(25)` **21.5 ms**, 1M loops **20.7 ms**, 1M float loop **22.9 ms** — the same order as hand-written C (19.6 / 19.2 ms). For arbitrary precision use `--no-fast` (still gcc; `fib(28)` 82.9 ms).
- **`impor run --native` / the `impor.bat` native launcher (patch6)**: development commands benefit from artifact speed too — `impor run --native x.impor` compiles then runs (cached in `~/.impor/run-cache`, recompiled when the source changes, falling back to the interpreter outside the subset); `impor.bat` uses `impor-fast.exe` when it sits alongside, executing the artifact directly on a cache hit. Measured: `impor <script>` 38–40 ms (versus 176.8 / 2061.0 ms for the bare interpreter). See [`docs/性能报告-v6.5.md`](docs/性能报告-v6.5.md).
- **Artifacts carry the I++ icon**: tcc has no windres, so after a successful build `impor/peicon.py` calls Windows `UpdateResource` to write all 7 icon sizes from `impor.ico` into the PE's `RT_ICON` / `RT_GROUP_ICON` — Explorer, the taskbar and file properties all show the I++ icon. `imporc.exe` carries it too.
- **Backend agreement**: the C backend and the AST interpreter produce character-identical output for the same script (asserted by unit tests).
- **First-version subset** (procedural): variables, arithmetic/comparison/logic, string concatenation and interpolation, if/elif/else, while, for-range, top-level functions, print/input/inputstr, common builtins (to_num/to_str/len/type/trim/upper/lower/strpad/strcut/abs/sign/min/max/clamp/randi/seed/randstr/sleep/now/clock).
- Classes/closures/exceptions/modules/arrays/dictionaries and friends get a **friendly error** from the C backend pointing you at the Python backend (`impor run` / `impor compile --exe`).
- The AST tree-walking interpreter is kept in full for teaching and full-feature execution; the `--backend` dual-backend architecture removes nothing.

## The WASM backend: artifacts without a toolchain (v4.9.0)

The second backend, sharing one semantic model with the C backend through two independent implementations: `impor wasm` compiles `.impor` straight into **standard WASM binary** (hand-written bytecode, no LLVM / wat2wasm / emscripten / C toolchain), and the artifact runs in a browser or Node.

```powershell
impor wasm examples\fib.impor -o fib.wasm          # produces fib.wasm
impor wasm examples\fib.impor --html fib.html       # also emits a demo page with the wasm inlined
node tools\wasm_run.js fib.wasm 75025               # compares against an expected output, exit 2 on mismatch
python tools\wasm_batch.py                          # 12 cases in one go (interpreter output → wasm comparison)
```

- Coverage: int64 arithmetic/comparison (overflow detection with the same E1012 semantics), **f64 arithmetic and comparison**, **string concat/repeat/equality/len/`+=`**, `if`/`while`/`for`, **`break`/`continue` (nestable)**, **real `and`/`or` short-circuiting (both levels)**, functions and recursion, print.
- Value convention: every value lives in an i64, and the interpretation is decided by compile-time inference (int as-is / float bit pattern / str `(ptr<<32)|len`); a variable name must stay type-stable and a function must be monomorphic at every call site, otherwise it is **rejected at compile time** rather than mis-guessed.
- Still explicitly rejected (with line/column, exit code 3): lists/dicts, classes, closures, generics, exceptions, float `%`, string `<`/`>`, the `int()`/`str()` builtins.
- Measured: 12 cases (4 numeric benchmarks + strings + break/continue ×2 + short-circuit + f64 + str2 + capability probes 02/03) all match the interpreter line by line, artifacts 800–1051 bytes; in the `and`/`or` case `1 == 2 and (10 / 0) == 0` does not trap, proving the right-hand side really is not evaluated.
- Browser side: pages produced with `impor wasm ... --html demo.html` render output identical to Node in real Chrome (since 4.9.0 the page imports `print_f64`, so float/boolean printing matches the interpreter: `3.0`, `True`).
- Capability boundaries and design: [`docs/第二个后端-WASM-4.9.0.md`](docs/第二个后端-WASM-4.9.0.md).

## The NVM backend: own bytecode + bundled VM (v5.3.0)

The third execution backend and the **first fully self-contained one with no external compiler**: the C backend needs gcc/tcc, WASM needs a host, while NVM compiles the AST into **stack bytecode** executed directly by the bundled virtual machine (NVM, Native bytecode Virtual Machine) — no gcc/tcc, no machine code, no register allocation. This is the mainstream shape of self-hosted runtimes such as CPython, Lua and the JVM: portable, debuggable, with serializable bytecode.

```powershell
impor vm run examples\fib.impor            # compile and execute immediately
impor vm compile examples\fib.impor -o fib.ibc   # compile only, producing a bytecode file
impor vm exec fib.ibc                      # load and execute .ibc directly
impor vm dump examples\fib.impor           # disassemble, printing bytecode mnemonics
impor vm run big.impor --big               # arbitrary precision (int64 by default, overflow raises E1012)
```

- **Bytecode files `.ibc`**: a JSON container (magic `IMPOR-IBC`), with main code and function CodeObjects inlined, and constant and name pools serialized alongside. A `.ibc` from `compile` can be copied to any machine with Impor and loaded with `exec`, producing output identical to `run` (round-trip asserted by unit tests).
- **Instruction set (30 opcodes)**: locals through slots (FAST), module variables through globals, closure variables through cells (DEREF); covering arithmetic/comparison/unary, short-circuit logic (`and`/`or` jump for real, never pre-evaluating the right operand), jumps and iteration, calls and returns, functions/closures, list/dict/slicing, attributes and subscripts.
- **Integer semantics aligned**: by default the same int64 contract as `impor run` — integer `+`/`-`/`*` (including unary minus) raise `OverflowError [E1012]` on overflow instead of silently wrapping; `--big` switches to arbitrary precision (Python integers), matching the interpreter's `--big`.
- **Closures**: cell boxes plus two-phase scope analysis — collect each scope's locals and candidate free variables first, then post-process free variables onto the enclosing function's locals and build cells; names declared `nonlocal`/`global` do not enter this scope's locals, matching interpreter closure semantics.
- **Supported**: variables and all procedural control flow (if/elif/else, while, for, break/continue), functions and recursion, closures and nonlocal, lambda, ternary, string interpolation, list/dict and their methods, common builtins.
- **Explicitly rejected (with line numbers, never silently changing semantics)**: `class`, `import`, `try/catch`, `raise/exception`, `match`, `defer`, `yield`, `await`, `have` type tests, `new` instantiation, and every concurrency builtin (`thread_spawn`/`mutex_*`/`atomic_*` …, rejected at compile time, no crash.log written); errors uniformly point you at `impor run` for the full-feature interpreter.
- **Verification**: all 12 cases in `tests/test_vm.py` pass (core semantics, `.ibc` round-trip, unsupported-feature errors, recursion depth protection, compile-time rejection of concurrency builtins, process-level byte-for-byte comparison with the interpreter); in the 11-probe capability matrix NVM supports 8 and explicitly rejects 3, with **no "computed wrong" cell**. 31 of 35 procedural examples pass directly; the other 4 are class/import boundaries with friendly errors.
- **v5.4.0 execution speedup**: hot opcode branches moved first, int64 overflow checks inlined, a fast path for single-argument calls — `fib(28)` in-process from about 4.90 s to about 3.58 s (−27%), with semantics and the `.ibc` format unchanged; the coverage plan is in `docs/rfc/0007-nvm-coverage-roadmap.md`.

## The OPTC backend: a textbook optimizing compiler (v5.5.0, register-based)

The fourth execution backend, adding the standard textbook (dragon book / Engineering a Compiler) optimizing-compiler backend pipeline on top of the three-address IR, with no external compiler or assembler: it emits register-based target code executed directly by a register machine.

```powershell
impor opt run examples\fib.impor           # compile and execute immediately
impor opt dump examples\fib.impor          # disassemble register target code (with block/interval/spill stats)
impor opt dump examples\fib.impor -o t.asm # write the disassembly to a file
```

- **Five pipeline stages**: ① basic-block partitioning + control-flow graph (CFG, identifying leaders and block successors); ② live-variable data-flow analysis (backward gen/kill fixpoint, computing live-in/live-out); ③ linear-scan register allocation (6 physical registers R0..R5, arguments passed starting from R0); ④ register-based target code (operands are physical registers/immediates/stack slots); ⑤ execution on the register machine, operating directly on the register array.
- **Spilling**: when registers run out, the variable whose live interval ends latest is spilled to a stack slot with a unique number, written after definition and reloaded before use; a high-pressure program really triggers this and the results are verified correct.
- **Supported**: the scalar procedural core — int/float/bool/str/none, variables, arithmetic/comparison/logic, if/else, while, functions and recursion, print.
- **Explicitly rejected (BackendError, no crash.log)**: list/dict, indexing/slicing, attributes, classes, try/catch, import, closures/lambda, exceptions, for-in, global scope, builtin calls (`len`/`int`/`str` …), more than 6 parameters.
- **Integer semantics**: still int64; `+`/`-`/`*` (including unary minus) overflow raises `OverflowError [E1012]`, division by zero is a runtime error — identical to the interpreter and NVM.
- **Verification**: all 21 cases in `tests/test_optc.py` pass (CFG reachability, data-flow equations, register counts within bounds and intervals non-overlapping, spill correctness, int64/division by zero, unsupported features, process-level comparison); `impor opt run` and `impor run` produce byte-identical stdout, `tests/test_vm.py`'s 12 cases stay green, and the capability matrix gains an OPTC column with no "wrong" cell. Design and boundaries: `docs/rfc/0008-optimizing-compiler-backend.md`.

## The Native64 backend: fully self-contained native x64 AOT (v5.6.0, hand-written machine code + PE32+)

The fifth execution backend and the first true AOT backend that **directly produces a double-clickable native exe**: on top of the three-address IR it encodes instructions into x86-64 machine-code bytes itself and generates a Windows PE32+ executable itself, calling no external toolchain such as nasm / gcc / ld. The comparable XLang x64 backend only emits assembly text and then calls external nasm/ld, producing neither machine-code bytes nor a PE; Impor doing fully self-contained machine code + PE is a genuine step beyond.

```powershell
impor native build examples\fib.impor -o fib.exe  # compile to a native exe (same-name .exe by default)
impor native run examples\fib.impor               # compile to a temp exe and run immediately
```

- **Three self-contained modules**: ① `x64asm.py`, the instruction encoder (REX/ModR/M/SIB/immediate/displacement encoding with label back-patching); ② `pe64.py`, the PE32+ linker (building DOS/PE/COFF/optional headers, sections, import table and IAT itself, back-patching RIP references); ③ `native64.py`, scalar type inference, reuse of OPTC's CFG/liveness/linear-scan allocation, machine-code emission and runtime routines.
- **Registers and stack frames**: R0..R5 map to non-volatile real registers (RBX/R12/R13/R14/R15/RDI), saved uniformly in the prologue and safe across CALL; the runtime routines `__rt_write` / `__rt_strlen` / `__rt_int_to_str` exist once globally and use only volatile registers; integer boundaries including INT64_MIN/INT64_MAX are all correct.
- **Supported**: the scalar procedural core — int/bool/str/none, variables, arithmetic/comparison/logic, if/else, while, functions and recursion (including 6 parameters and deep spills), print.
- **Explicitly rejected (BackendError, no crash.log)**: floats (SSE/dtoa is planned), list/dict, indexing/attributes, classes, try/catch, import, closures/builtin calls, more than 6 parameters.
- **Verification**: all 41 cases in `tests/test_native64.py` pass (byte-level encoding, PE structure, type inference, real exe execution, byte-for-byte comparison with the interpreter, rejection paths); the capability matrix gains a Native64 column, with no "wrong" cell across six backends. Design and boundaries: `docs/rfc/0009-native-x64-aot-backend.md`.

## Two gates: performance and semantics (since v4.8.0)

"Fast" and "supported" used to be claims in prose; now scripts verify them:

```powershell
python tools\bench_gate.py --check        # performance: 4 benchmarks × 2 modes (interpreter/native); exit 1 if 30% over baseline or output mismatches
python tools\capability_gate.py --check   # semantics: 10 probes × 3 backends; exit 1 if any cell disagrees with docs/CAPABILITIES.json
```

- `bench_gate`'s baseline lives in `bench/baseline.json` (interp fib25 2.3905 s / native fib25 0.0164 s …); `--record` re-samples and `--limit` adjusts the threshold. The baseline also records the compiler identity (`cc`), so **a machine without x86_64 gcc falls back to 32-bit tcc and the native mode is reported as `SKIP(cc)` instead of a false regression**.
- `capability_gate` separates "supported / explicitly rejected / **computed wrong**" — the third must be 0 cells before a release is allowed, and the matrix is generated into `docs/CAPABILITIES.md`.
- The first-compile cliff was dismantled as well: `impor run`'s first run dropped from 1.46 s to 1.056 s (emitting an `-O1` quick tier first while `native_upgrade.py` builds the full LTO tier in the background; the second run takes 0.511 s).

## License

**Code: Apache-2.0** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).
**Name and logo: not licensed** — the marks *Impor* and *I++* and the project logo may not be used by forks or derivatives. See [TRADEMARK.md](TRADEMARK.md).

## Toolchain (v2.3 P1)

### LSP language server

`impor lsp` provides a standard LSP service (stdio JSON-RPC), with a VS Code extension in `vscode-impor/`:

- **Diagnostics**: real-time syntax errors and undefined variables while editing `.impor`
- **Goto definition / hover / document symbols**: F12 to jump, hover for signatures, outline view
- **Module search paths**: `impor.toml` aware (diagnostics infrastructure reserved)

```powershell
# install the extension in VS Code (development mode)
cd vscode-impor
npm install && code . && F5
# or package and install
npm install -g @vscode/vsce && vsce package
code --install-extension vscode-impor-2.3.0.vsix
```

### Formatting and static checks

```powershell
impor fmt program.impor          # 4-space indentation, trailing whitespace cleanup, blank-line compression, operator spacing
impor fmt program.impor --max-line 88   # wrap long calls/arrays at top-level commas inside brackets (v3.9)
impor check-fmt program.impor    # CI check whether formatting is clean (exit code 0/1)
impor lint program.impor         # undefined variables / unused variables / unused imports / unreachable code
impor lint --fix program.impor   # auto-remove unused imports, prefix unused variables with _ (v3.9)
impor ir program.impor           # 4.4: print the three-address IR (the single IR the AST lowers to)
impor ir program.impor --run     # execute with the IR reference evaluator (for cross-checking); --stats for instruction counts
# lint suppression: inline `# impor-lint-ignore[: rule1,rule2]`, file header `# impor-lint-ignore-file`,
#                   or impor.toml `[lint] disable = ["rule"]`
```

### Package manager

```powershell
impor pkg install ./path/to/pkg       # local source package (with impor.toml)
impor pkg install git+https://...     # git repository source
impor pkg install mylib@0.2.0         # specific version from a private registry
impor pkg install mylib= >=0.2        # highest version satisfying a constraint
impor pkg install --frozen            # restore from impor.lock and verify every hash (CI)
impor pkg list                        # project dependencies + installed packages
impor pkg lock                        # create/refresh impor.lock (versions/sources/hashes/transitive deps)
impor pkg lock --check                # verify the lock file against the cache
impor pkg check                       # same as lock --check
impor pkg upgrade [name]              # re-resolve and upgrade from registry/git sources
impor pkg registry                    # show registry URL and token status (never prints the token)
impor pkg pack ./mylib -o dist        # deterministic packaging (same content ⇒ same sha256)
impor pkg publish ./mylib             # pack, upload the archive, update index.json
impor pkg publish dist/mylib-0.2.0.zip --force   # overwrite the same version
impor pkg outdated                    # check upgradable dependencies against lock sources
impor pkg prune                       # drop unreachable versions from the cache
impor pkg remove mylib                # uninstall
```

Installed packages go into the platform's standard cache directory (Windows `~/.impor/pkg`; Linux/macOS follow XDG) and are added to the module search path automatically (`import mylib` just works).

**Lock files**: `impor.lock` v1.1 records the version, source, 12-character directory hash, full `dir_sha256`, archive `sha256` and `requires` for direct and transitive dependencies. Commit the lock file and CI can reproduce the same dependencies with `impor pkg install --frozen`; any version or content drift returns 1.

**Private registries**: write in `impor.toml`

```toml
[registry]
url = "https://registry.example.com/impor"
token_env = "IMPOR_TOKEN"   # IMPOR_REGISTRY can also override url
```

The index is `<url>/index.json`:

```json
{
  "packages": {
    "mylib": {
      "0.1.0": {"url": "mylib-0.1.0.zip", "sha256": "…64 hex chars…"},
      "0.2.0": {"url": "mylib-0.2.0.zip", "sha256": "…64 hex chars…"}
    }
  }
}
```

Archives are zip files (`impor.toml` at the root or in a single top-level directory) and must provide `sha256`; a missing hash refuses installation. HTTP sources send `Authorization: Bearer <IMPOR_TOKEN>`. `file://` and local paths work too, which is handy for offline private registries.

**Publishing to a private registry**: `impor pkg pack` pins zip timestamps, permission bits and entry order, so identical content always yields the same `sha256`; `impor pkg publish` accepts a directory (packed automatically) or a `.zip` (metadata read from `impor.toml`), uploads the archive, then reads or creates `index.json` and writes `url` + `sha256`; an existing version requires `--force`. HTTP sources upload with `PUT` carrying the Bearer token automatically, while `file://` and local paths write files directly. `impor pkg outdated` compares each dependency against the highest version allowed by its constraint in the lock source, and `impor pkg prune` clears cached versions no longer referenced by any lock file or dependency.

**VS Code extension**: `vscode-impor/vscode-impor-4.2.0.vsix` is actually packaged and installable with `code --install-extension`; marketplace publishing steps are in `vscode-impor/PUBLISH.md`, requiring the publisher `impor-lang` and `VSCE_PAT`.

## Changelog

### v5.12.0 (real binaries, real TLS, real WASM DOM: capabilities shipped, not just documented)

The 5.11.0 conclusion was "we can only reach the encoding and documentation layers". This release overturns it: the source is still pure `.impor`, but FFI calls system DLLs directly, and all three items actually shipped.

- **Arbitrary binary output**: new `std.mem` (`VirtualAlloc` + byte-wise `memset` + write to disk) and `std.netbin` (winsock `send(fd, addr, len, 0)`, bypassing `cstr`'s NUL truncation).
  Measured: a **20,798-byte PNG whose sha256 matches the source file**, and 256 bytes `0x00..0xFF` at `/bytes.bin` intact.
- **TLS delegated to nginx and measured**: `apps/impor_binhttp/deploy/` (self-signed certificate script + nginx config template) plus a rewritten `docs/部署-nginx-TLS.md`.
  `https://127.0.0.1:8443/shot.png` still matches its hash after TLS, and the 256-byte stream is still complete.
- **Minimal WASM DOM binding**: `apps/impor_wasm_dom/emit.impor` assembles WASM bytes itself, producing a 139-byte module that imports `env.dom_text(i32,i32)` and exports `memory`/`run`;
  Node validates the structure, Node runs it to get text, and a WebView2 screenshot confirms the WASM rewrote the DOM.
- Pitfalls recorded in the docs: this machine's kernel32 has no `InterlockedExchange`; `VirtualAlloc` returns small low addresses; FFI can write memory but cannot read memory into an integer;
  `ffi_call` absolute paths must go through the root `.impor/ffi_allow.json` allowlist.

Details in `docs/std-mem-netbin.md`, `docs/wasm-dom.md`, `docs/rfc/0014-binary-netbin-wasmdom.md`, `apps/impor_binhttp/README.md`, `apps/impor_wasm_dom/README.md`.

### v5.11.0 (bytes and DOM both in pure .impor: `std.bytes` + `std.ui`, not one line of Python/C/JS)

Self-hosting is in progress and this round's hard constraint was "only .impor". "Add a real bytes type" and "add a DOM import section to WASM" both require touching the compiler, runtime and bindings, so instead two pure-Impor modules shipped and the capability boundary was written down.

**`std.bytes` (byte encoding layer)**

- A byte string is a string of code points 0..255: one character is one byte, `len()` is the byte count, and slicing/concatenation need no runtime changes.
- Real UTF-8 encode/decode (`from_text/to_text`, invalid sequences replaced with U+FFFD), `to_hex/from_hex`, `to_base64/from_base64`,
  `data_uri` (inline small images into HTML), `len_of/get/slice/concat/reverse`, `has_nul/is_text_safe`.
- Boundaries: bytes cannot go straight into `std.socket.send` (`cstr` truncates at NUL) and `fileread` cannot serve as a byte source;
  real binary transport still needs binding-layer support, and large files are left to an nginx static directory.

**`std.ui` (DOM driver layer)**

- The WebView2 host `ExecuteScriptAsync`es each pipe line directly, so Impor just assembles JS to change the DOM, with zero dedicated JS on the page.
- `connect/valid/close`, `text/html/attr/add_class/remove_class/css/remove/append_text`, `eval_js`,
  `on/poll_event` (events come back as `{k:"ev",sel,ev}`).
- Write-only, no read (`ExecuteScriptAsync` has no return value); to read a value, have the page `postMessage` it back.

**Example `apps/impor_ui` (really run, with a screenshot)**

- `python Impor.py run apps/impor_ui/demo.impor`: open a window → 4 DOM-writing commands → install a click listener →
  inject a click → receive the event → screenshot and exit. Evidence: `apps/impor_ui/_shot.png`.
- Four pitfalls fixed on the .impor side and documented in `apps/impor_ui/README.md`: writing immediately after connect blocks, repeated short-timeout reconnects deadlock themselves,
  ffi's `-1` becomes `4294967295` and breaks conditionals and loops, and the host screenshot path must not contain non-ASCII characters.

**Docs**

`docs/rfc/0013-std-bytes-and-ui.md`, `docs/std-bytes.md`, `docs/wasm-dom-plan.md` (WASM DOM still lacks an import section/
JS glue/memory contract; deferred until after self-hosting), `apps/impor_ui/README.md`, `docs/部署-nginx-TLS.md` (TLS delegated to nginx).

**Acceptance**: `bytes_selftest` 29/29, `apps/impor_ui` runs with a screenshot, `verify_claims.py` 22/22.
Zero surface change: keywords still 55, error codes still 30 — **no new syntactic sugar, no new keywords**.

### v5.10.0 (Impor as a server: socket binding + pure-Impor HTTP service + piped WebView2, no sugar)
- **The one missing backend gate closed**: new `bindings/socket` (C over Winsock, `listen/accept/recv/send/close` compressed into small integer handles) plus the `impor/std/socket.impor` wrapper; the HTTP/1.1 protocol layer is 100% `impor/std/httpd.impor` (about 700 lines), with `/users/:id` routing, query/body/form parsing, `/static/` mounting, keep-alive, 405/404/500 and a worker pool.
- **Examples and acceptance**: `apps/impor_httpd/` starts with one command (`python Impor.py run apps/impor_httpd/server.impor 8080`), and `verify.impor` passes all 28 end-to-end checks (no mojibake for Chinese, `Content-Length` in bytes, 8 concurrent clients, static-file MIME types, `../` → 403).
- **Front end moved to a real message channel**: the WebView2 host gained `--pipe`, replacing "write a file + poll every 200 ms" with a named pipe; page → Impor is immediate, Impor → page is picked up and executed within 30 ms; the old file bus remains for compatibility. Unattended self-test 7/7.
- **native64 fixed ffi frame misalignment**: the call area (shadow space + stack arguments) must sit flush against `rsp`, and ffi argument staging and wide-char buffers now use `rbp`-relative addressing; `str/cstr` return conversion was added (`GetCommandLineA` no longer prints a single quote). Layout notes in `docs/native64-ffi.md`.
- **Explicitly unsupported**: no TLS, no `chunked`, no HTTP pipelining, binary responses cannot be sent (strings cannot hold NUL); one process serves 8 listeners / 64 connections.
- Zero surface change: no new keywords, no sugar, no synonyms.

### v5.7.0 (Native64 fully mature: float/container GC/ELF64/debugging/monomorphization, no sugar)
- **Floats and numeric conversion**: SSE2 arithmetic/comparison/conversion, with hand-written machine code for `dtoa/atod` (double ↔ decimal string, no libc); stack arguments lift the 6-parameter limit; builtins `len/int/str/ord/chr/div/range` and for-in iterators; `div()` floors, `%` floors.
- **Containers and multiple targets**: heap list/str/iterators with mark-sweep GC; the same IR emits PE32+ and static ELF64 (`--elf/--linux`, no dynamic linker/libc/PLT/GOT).
- **Debug info**: a global slot for the current line number; runtime errors print "runtime error (line N): message", and integer division by zero traps with a line number.
- **Correctness fixes**: enum members inlined at compile time (fixing cross-function access), generics monomorphized per call site (fixing int/float/str mixed calls computing wrong values), plus dtoa stack overflow, `/` wrongly taking the integer path, and STORE target type misalignment.
- **Verification**: 55 cases in test_native64 + 105 core tests green, 222 semantic tests green (2 skipped); 19/19 compilable examples byte-identical to the interpreter, 0 mismatches. Design in `docs/rfc/0010-native64-maturation.md`.
- Zero surface change: no new keywords, no sugar, no synonyms.

### v5.6.0 (pure self-contained native x64 AOT: hand-written machine code + PE32+, zero external toolchain)
- **Fifth execution backend Native64 added**: three-address IR → self-written x86-64 machine-code bytes → self-written PE32+ executable, producing a double-clickable exe, with no nasm/gcc/ld. XLang's comparable backend only emits assembly text and then calls external nasm/ld; this backend genuinely goes further.
- **Three self-contained modules**: `x64asm.py` (instruction encoder), `pe64.py` (PE32+ linker), `native64.py` (type inference + register reuse + machine-code emission + runtime routines); new CLI commands `impor native run|build`.
- **Capabilities and boundaries**: scalar procedural core (int/bool/str/none, control flow, recursion, 6 parameters, deep spills, including INT64_MIN); floats/containers/builtins are cleanly rejected at compile time with BackendError and no crash.log.
- **Verification**: 41 cases in `tests/test_native64.py` green, byte-for-byte compared against the interpreter; the capability matrix gains a Native64 column with zero error cells across six backends.
- Zero surface change: no new keywords, no sugar, no synonyms.

### v5.4.0 (NVM execution speedup + capability roadmap, no sugar)
- **NVM performance**: hot branches reordered, int64 overflow checks inlined, single-argument call fast path; `fib(28)` in-process from about 4.90 s to about 3.58 s (−27%), CLI `vm run` from about 5.04 s to about 3.73 s; integer semantics such as `E1012` unchanged.
- **Capability roadmap**: new `docs/rfc/0007`, phasing in import → exceptions → classes → concurrency, each stage verified by comparison and still explicitly rejected while incomplete.
- **Engineering hygiene**: fixed the main development worktree drifting from the release artifact; after backporting, that worktree's tests are all green.
- Zero surface change: keywords still 55, std modules still 37, error codes still 30 — **no new sugar, no synonyms, no new keywords**.

### v5.3.0 (own bytecode backend NVM, no sugar)
- **New self-owned backend**: `impor vm` compiles the AST into stack bytecode executed by a bundled VM, **without gcc/tcc and without generating machine code**; alongside the C and WASM backends, it is the first fully self-owned execution backend.
- **Four subcommands**: `run` (compile and execute), `compile` (emit an `.ibc` bytecode file), `exec` (load an `.ibc`), `dump` (disassemble).
- **Boundary**: supports the procedural core, function recursion, closures and nonlocal, lambda, ternary, string interpolation, list/dict; `class`/`import`/`try`/`raise`/`match`/`defer`/`yield`/`await`/`have` produce clear errors pointing to `impor run`.
- Baseline unchanged: keywords still 55, std modules still 37, error codes still 30 — **no new sugar, no synonyms**; the capability matrix includes an NVM column (8 of 11 probes supported / 3 explicitly rejected, zero error cells).

### v5.2.0 (scientific notation + 17 new builtins, no sugar)
- **Scientific notation**: numbers accept `e/E` exponents with signs, e.g. `1e3`, `2.5E-4`, `1_000e+2`; `1e` without an exponent keeps the old behavior, and the `1..5` range syntax is unchanged.
- **4 string builtins**: `strsplit` `strcount` `strstart` `strend`
- **4 array builtins**: `arrinsert` `arrremove` `arrsort` `arrcount` (return new arrays, never mutating the original)
- **3 numeric builtins**: `round` (half-to-even) `floor` `ceil`
- **6 logic/functional builtins**: `any` `all` `map` `filter` `zip` `enumerate`
- Builtin total 124 → 141; keywords still 55, std modules still 37, error codes still 30.
- The new builtins work in the interpreter and in transpiled Python output; the C backend does not support them yet and gives a friendly error.

### v5.1.1 (standalone output window now opens automatically)
- Every "Run" opens a standalone output window automatically; no manual "Standalone window" click. If the window exists it is raised rather than duplicated.
- Added a regression check for the auto-open (close the window, run → it reappears with output); regression suite 40/40 OK.
- Baseline unchanged: 55 keywords / 124 builtins / 37 modules / 30 error codes.

### v5.1.0 (editor: standalone output window + run in a system console, like Python's own window)
- **Standalone window**: a "Standalone window" control in the output panel header pops output into a separate Toplevel window, copying history and colors faithfully and syncing in real time; "Clear" acts on both.
- **Console run**: a "Console" button runs the current code in a brand-new system console window (its own black window, closing on any key), matching the Python double-click/terminal experience.
- Zero language change: 55 keywords / 124 builtins / 37 modules / 30 error codes, no new sugar.
- Gates: regression suite 40/40 OK (including the editor headless suite), formatting 241/241.

### v5.0.1 (fix: backpropagation error when subtracting two tensors)
- **Bug**: the backward closure of `_autograd.sub` mistakenly wrote `g.data` (the gradient is itself an NDArray with no `.data`), so any computation graph containing a tensor subtraction (e.g. mean squared error `sub(pred, y)`) threw `AttributeError: 'NDArray' object has no attribute 'data'` on `backward()`.
- **Fix**: changed to `g.mul(-1.0)`; added the regression test `test_sub_gradient` (analytic gradient check); `test_imporai` is now 14/14 OK.
- Baseline unchanged: 55 keywords / 124 builtins / 37 modules / 30 error codes.

### v5.0.0 (AI numeric stack: C ndarray kernel + autodiff + training loop, zero syntax change)
- **C numeric kernel `impor/native/imporai.dll`** (built with gcc, source `impor/native/imporai.c`): contiguous float64 multi-dimensional arrays, shape/strides, element-wise ops, reshape/transpose, **matrix multiply**, bias broadcasting, row sums, random numbers (including normal `randn`).
- **`imporai` package** (`import imporai`): NDArray binding, Tensor autodiff (gradients for matmul/linear layer/tanh/sigmoid/relu/log, analytic gradients matching numeric ones), SGD/Adam optimizers, binary model save/load (`save_model`/`load_model`).
- **End-to-end example `examples/ai_train.impor`**: a two-layer MLP for 2D binary classification, training loss 0.184 → 0.0012 over 30 epochs, accuracy **40/40**, model saved and reloaded.
- **Gates**: new `tests/test_imporai.py` 13/13 OK; conformance 2/2 OK (1162 s); `KEYWORDS` still 55 and the API baseline 55-124-37-30 unchanged — **no new syntax or sugar**, all of it standard library and runtime.
- **Boundaries (listed honestly)**: CPU-only, float64; autodiff covers common training operators, not a complete operator library; the lexer still lacks scientific-notation literals (examples use decimals).

### v4.9.2 (`have` gets syntax highlighting: editor / Qt / LSP / VS Code)
- **Problem**: `have` is a soft keyword (not in `KEYWORDS`), while every highlighter historically only recognized `KEYWORDS`, so `have` in `if a have int:` rendered as an ordinary identifier.
- **Fix**: `impor/lexer.py` gained `HIGHLIGHT_KEYWORDS = KEYWORDS | IMPLEMENTED_SOFT_KEYWORDS` (59 words, including `have` / `static` / `readonly` / `this`). All four highlighting paths switch to it: the Tk editor (`editor_pane.highlight`, `kw` color), Qt highlighting (`kernel3`), LSP semantic tokens (`lsp.semanticTokens`) and completions. `KEYWORDS` is still 55 and `var have = 1` still works.
- **VS Code**: `vscode-impor/syntaxes/impor.tmLanguage.json` gained a `keyword.operator.type.impor` rule (matching `\b(have)\b`), colored separately from `if`/`var`.
- **Regression**: `tests/test_v491.py` grew from 8 to **12 items** (adding "Tk really tags", "syntax file contains have", "LSP uses HIGHLIGHT_KEYWORDS"), 12/12 OK; `test_v372` 4/4 OK; `check-fmt 240/240`; API baseline still **55-124-37-30** (nothing touched `KEYWORDS`).

### v4.9.1 (WASM to 6/10: lists / dicts / classes + the new `have` syntax)
- **WASM containers**: `list` and `dict` both have literals, `len()` and subscript reads (`a[1]` / `d["k"]`). Values still live in i64: a container handle is `(ptr<<32)|element count`, `list` uses 8 bytes per slot and `dict` 16 bytes per entry (packed string key + value). New helpers `alloc` (bump) / `list_get` / `dict_get` at indices 14/15/16; `len()` still avoids a call by masking the low 32 bits. Out-of-bounds and negative indices always trap (the interpreter raised IndexError then; neither side returns a wrong value).
- **WASM classes**: `class` / `def __init__` / `set self.x` / method calls / `new P(...)`. Objects are raw memory blocks with field order fixed by the writing order of `set self.x` in `__init__`, 8 bytes per field; methods are ordered after top-level functions and before `main`, with `self` as local 0. Inheritance, interfaces and class attributes are explicitly rejected (WASM has no runtime field table, so guessing a layout means computing wrong values).
- **New syntax `have`**: `x have int`, a type test accepting `int / float / str / bool / list / dict / any class name / object` on the right. It sits at the comparison level (`a have int == True` parses as `(a have int) == True`), so it works in `if`/`while` conditions and chains (`a have int and b have str`). **Soft keyword**: not in `KEYWORDS`, so the identifier `have` still works.
  - Interpreter: a real runtime test with the same contract as `typename()` (`bool` is separate; `1 have float` is false, `True have int` is false).
  - C backend: new runtime `rt_have(Val, const char *)` reusing `rt_type()` — a **real runtime test**, line-for-line identical to the interpreter.
  - WASM: slots carry no runtime tag, so it folds by compile-time type (`var a = 3` makes `a have int` always true). Types are inferred precisely (int never poses as float, str never as int), but for code where the same variable holds different types over time WASM reports a type instability — documented in `docs/第二个后端-WASM-4.9.1.md`.
- **Capability matrix**: WASM 3/10 → **6/10** (`04_list` / `05_dict` / `06_class` moved to "supported"), plus an 11th probe `11_have`; batch regression **16/16 MATCH**, still **zero "wrong" cells**.
- **Not done (listed honestly)**: WASM closures / generics / exceptions / `int()` `str()` conversion (still explicitly rejected), WASM container reclamation (bump only grows, so repeatedly creating containers in a long loop exhausts the 1 MiB heap), and the two v4.9.0 leftovers (NaN-boxing itself, Linux/macOS runtime evidence) are unchanged.

### v4.9.0 (WASM f64 / strings / break-continue / real short-circuit + browser demo page + install directory rename)
- **WASM f64**: `f64.add/sub/mul/div/neg` (0xA0–0xA3 / 0x9A), six comparisons (0x61–0x66), implicit `int → float` promotion; the value convention becomes "everything lives in an i64, interpretation is decided at compile time" (int as-is / float bit pattern / str `(ptr<<32)|len`). New `env.print_f64` import, printing aligned with the interpreter (`3.0` keeps `.0`, `True`/`False` are no longer `1`/`0`).
- **WASM string operations**: `+` (`str_concat`, `memory.copy` + bump allocation), `*` (`str_repeat`), `==`/`!=` (`str_eq`, byte-wise), `len()` (mask the low 32 bits, no call), `+=`. The global `__heap` holds index 0 (initial 131072), memory is 4 pages; three helpers take indices 11/12/13.
- **WASM break / continue / real short-circuit**: the `ctrl` block nesting stack computes `br` immediates by relative depth; `while` = `block(brk)+loop(cont)`, `for` = `block(brk)+loop(blk)+block(cont)` (continue lands before `i += step`). `and`/`or` short-circuit at **both the expression and condition levels**; `flow2` asserts with `1 == 2 and (10 / 0) == 0` that the right side really is never evaluated (no trap).
- **Browser demo page fixed**: the `--html` template gained the `print_f64` import and takes the subtitle version from `__version__`; opening the `wasm_f64` demo page in real Chrome matches Node line by line.
- **Capability matrix re-recorded**: WASM 1/10 → **3/10** (`01_int` / `02_float` / `03_str` supported, the other seven still explicitly rejected), still **zero "wrong" cells**; `docs/CAPABILITIES.md` / `.json` refreshed from measurement.
- **Install directory renamed**: `Impor 4.0.0` → `Impor 4.9.0`, with the desktop `Impor 编辑器.lnk` target/arguments/working directory updated (`impor.bat` locates itself with `%~dp0`, so no change needed).
- **Not done (listed honestly)**: the 8-byte NaN-boxing itself (this round only did a whole-tree backup (`D:\ImporWork\backup_490_pre_nanbox`) and design review; `Val` remains a 16-byte tagged union), and Linux/macOS runtime evidence (no WSL distro, docker/qemu/wine/zig on this machine — physically unavailable; the ubuntu/macos C-backend steps in `.github/workflows/ci.yml` are an executable evidence chain, but no run log was produced locally).

### v4.8.0 (performance into CI + two-tier first compile + WASM as second backend + capability-matrix gate)
- **Performance from "claim" to gate**: `tools/bench_gate.py` with four benchmarks and two modes (`interp:` tree-walking / `native:` C backend exe), baseline committed in `bench/baseline.json` (interp fib25 2.3905 s, native fib25 0.0164 s, native sum2m 0.0166 s …), 30% threshold by default, `--runs` adjustable. **Output mismatch / crashed process / missing case all exit 1** — a harder rule than timing.
- **First-compile cliff split in two**: `impor run`'s first run 1.46 s → **1.056 s** (emit an `-O1` quick tier first), with the `.c` file handed to `impor/native_upgrade.py` to build the full `-O2/-O3 + LTO` tier in the background, atomically replaced via `os.replace`, 6 retries when busy, silent on failure; the second run takes **0.511 s**. `tcc` and explicit `-O0/-O1` remain single-tier and make no pretence of LTO.
- **WASM as second backend**: `impor wasm FILE -o OUT.wasm [--html PAGE.html]`, hand-written WASM binary (LEB128/sections/vec/names built from scratch, five i64 helpers with overflow checks), **no LLVM / no wat2wasm / no C toolchain**. Four numeric benchmarks plus string cases all MATCH, artifacts 482–608 bytes; anything outside the subset (floats/string ops/containers/classes/closures/generics/exceptions/short-circuit) is rejected at compile time with line and column, exit code 3.
- **Capability matrix gated**: `tools/capability_gate.py` + `bench/caps/`, ten probes × three backends, separating "supported / explicitly rejected / **computed wrong**". Current: interpreter 10/10, C backend 10/10, WASM 1/10 (int64 fast path), **zero "wrong" cells**; the matrix is generated into `docs/CAPABILITIES.md` + `.json`, and `--check` exits 1 when any cell changes.
- **Three real WASM bugs found and fixed this round** (all with evidence, none guessed): `i64.rem_s` mis-encoded as `0x80` (`div_u`) made `mod1m` print 71428071429 instead of 2999997 — `sum(floor(i/7))` happens to equal that number, which is how the opcode was tracked down; string offsets counted from 0 instead of the data-segment base 1024, making `print("a =", a)` print " 3"; generic functions not rejected but compiled as single-signature i64, so `max2("a","b")` hit a compile-time `call[0] expected i64, found i32` — now explicitly rejected with a pointer to the C backend.
- **Docs**: `docs/第二个后端-WASM-4.8.0.md`, `docs/Impor 4.8.0 发布说明.md`, `docs/CAPABILITIES.md`.
- **Not done (listed honestly)**: WASM f64 and string operations (currently explicit rejection), WASM `break`/`continue`/short-circuit, the 8-byte NaN-boxing itself, Linux/macOS runtime evidence, GUI mouse-and-keyboard automation.

### v4.7.2 (Val as a 16-byte tagged union + language-level inlining + measured range-proof gains)
- **Val tightened from 56 to 16 bytes**: six pointer slots merged into an anonymous union (a value has exactly one type), with `v.t`/`v.i`/`v.s` syntax unchanged and 895 field-access sites untouched. The cost was one pitfall: the old "zero every slot then assign the target slot" pattern cleared the pointer just written under a union (all strings printing `(null)`), so 23 construction sites were unified to "write only the tag + target payload". Two gates added: the compile-time static assertion `val_size_must_be_16` and the source-level `tools/check_val_layout.py`.
- **Measured (same machine, same script, same gcc -O3, only the Val layout differing)**: peak RSS for a 1M-element array **52.54 MB → 18.44 MB (−64.9%, 2.85×)**; `sum1e8` best of 8 runs 0.0457 → 0.0452 s (−1.1%, within noise — that loop uses native `long long`, `Val` never enters the inner loop, so unchanged time is the correct result).
- **General language-level inlining** (`impor/inline.py`): small single-`return` functions are expanded at the call site, with whitelist-style criteria (≤40 nodes, ≤4 parameters, no Call/side effects/control flow, not self-recursive; when a formal parameter is used more than once the actual argument must be pure). **Diagnostic-position policy fixed**: the inlined subtree's line/column is rewritten to the call site — measured, `mul2(big)` overflow reports line 8 (the user's call line), while with inlining off it reports line 4 (the function body) plus `mul2(line 8)` on the stack. Switches `IMPOR_NO_INLINE` / `_MAX_NODES` (40) / `_DEPTH` (2) / `_TRACE`; the summary now reports "inlined: N sites".
- **Range-proof gains re-measured**: `IMPOR_NO_RANGEPROOF` comparison **0.0648 → 0.0410 s (1.58×, −36.7%)**, against plain C `-O3` at 0.0446 s.
- **Cross-platform cross-compilation (Zig 0.13.0)**: `tools/cross_build.py` hands Impor's generated C to `zig cc`, and all four targets link — Linux x86-64 static ELF (426 KB, no `PT_INTERP`), Linux aarch64 static ELF (1.2 MB), macOS x64 and arm64 Mach-O. **Compile and link proven, execution unverified** (Windows kernel here, no WSL/docker/qemu-user). See `docs/交叉编译-4.7.2.md`.
- **Fixed a cross-drive build crash**: when the source sat on `C:` and std modules on `D:`, the module fingerprint's `relpath` threw `ValueError` and `impor build` failed outright; now caught with an absolute-path fallback, turning `verify_release`'s `stdlib_c` from FAIL to OK.
- **The 8-byte NaN-boxing is still not done**, but the obstacle is quantified (`docs/nanboxing-design.md`): 895 field-access sites (820 reads / 75 writes, reproducible with `tools/count_val_access.py`), and the full int64 range directly conflicts with tag bits inside a 64-bit payload, so a language-level semantic decision comes first.
- **Not done (listed honestly)**: the 8-byte NaN-boxing itself, **runtime** evidence on Linux/macOS (compile and link only), inlining of method calls and multi-statement functions, and switching the main `pkg install/lock` flow to the new solver.

### v4.7.1 (self-hosting fixpoint holds + language-level TCO / constant elision + package index solving)
- **Self-hosting fixpoint holds**: `tools/selfhost_fixpoint.py` runs A → B → C → D with **C.c == D.c byte for byte** (340441 bytes, identical SHA256 on both sides, `a.c` being the same file), and the binaries differ only in PE timestamp and checksum after relinking with identical arguments. Four real blockers were fixed: the bootstrapper must be rebuilt with the current front end (the repository's old `imporc_py.exe` embeds an old runtime and cannot even launch `where.exe` via `CreateProcessW`); the seed compiling itself blew a 1 MB stack with `0xC00000FD` (raised to 64 MB); `.bat` files are not PE, so `bootstrap/cc64stub.c` was added as a same-name PE stub; and binary comparison requires identical arguments and source file names (the first version falsely reported a 757272-byte difference).
- **`system()` fixed to POSIX semantics**: the Windows side uniformly goes through `cmd.exe /c`. Measured: `.bat` exit codes propagate (rc=7), `.cmd` (rc=9), `echo hi > f` (rc=0 with the file created); the old implementation returned `-1` for all three.
- **Language-level self tail recursion → while**: `impor/monomorph.py` turns `return f(...)` into "compute arguments into temps → write back to formals → `continue`" wrapped in `while(1)`; `IMPOR_NO_TAIL=1` disables it. `-O0` comparison: the TCO version finishes in 0.24 s, while the non-TCO version hits `0xC00000FD` after 8.31 s. Constant specialization looping forever on self recursion was forbidden, so the two never combine.
- **`-O3` + `-flto`**: `-flto` is appended for non-`--lib` gcc builds; on link failure it is dropped and retried, recording `lto=fallback` in the summary.
- **Range proving + constant specialization**: `impor/rangeproof.py` decides whether an arithmetic point stays inside int64 and skips `rt_ck_*` when it does; all-literal call sites specialize to `gp_f_i64_k<constant>`. Measured generated body: `for (v_i = 0; v_i < 100000000LL; v_i += 1) { v_total = (v_total + v_i); }` — no checks, correct output. **Performance numbers were not re-measured on an idle machine and are not quoted in this version.**
- **Package index + version constraint solving**: new `impor/versionsolve.py` (`^ ~ >= <= != ==`, multi-segment conjunctions, DFS+backtracking+MRV, clear error beyond 200 nodes) and `tools/pkg_index.py` (index/verify/resolve/selftest). `pkgmgr`'s conflict test became a real interval intersection, so `>=1.0` and `>=1.0,<2.0` no longer produce false conflicts. The selftest passes end to end.
- **Binding generator**: `tools/bindgen.py` generates Impor bindings from C headers — stdio.h → 36 wrappers / 110 skipped, with `puts` returning 0 end to end.
- **POSIX audit and build script**: `tools/check_posix_port.py` reports 0 unprotected fatal calls; `--static` + `tools/build_posix.sh` + three-platform CI. **Linux/macOS artifacts cannot actually be built on this machine.**
- **Single source of truth for versions**: `tools/version_sync.py --set/--check` governs `IR_VERSION`, `vscode-impor/package.json`, both baselines, packaging scripts, the self-hosting seed banner, the README and `docs/claims.md`, fixing the hard-coded `VER` in `pack_release.py`.
- **Not done (listed honestly)**: NaN-boxing / tagged value representation (requires rewriting `Val` and all C generation), general language-level inlining, real Linux/macOS build evidence, re-measuring range-proof performance, and switching the main `pkg install/lock` flow to the new solver.

### v4.7.0 (five refinements: real types / real optimizer / real numbers / real gates)
- **Gradual type checking**: new `impor/semantic.py` adds `arith-type` (arithmetic whose two sides cannot both be valid), `int-range` (literals outside int64) and `missing-return` (annotated to return but with no `return`) on top of the existing hard gates. **WARN by default**, ERROR only with `--strict-types` — not a single old script breaks. New `impor check-types FILE... [--json] [--strict-types]` (also accepts directories). Across the whole repo, **267 `.impor` files: 0 warn / 0 error**; the first version reusing the parent's "type guessing" produced 8 false warnings on the self-hosting seed and was changed to trust only literals and annotations (`_strict_type`). See [`docs/类型注解边界.md`](docs/类型注解边界.md).
- **Monomorphization extended from "literals fix the type" to "annotations fix the type"**: a non-generic function such as `def sum_to(n: int) -> int` can now generate `gp_sum_to_i64(long long)`; native instances support `for i in range(...)`; `+ - *` go through `rt_ck_*`, **keeping E1012 rather than silently wrapping**. Two switches, `--no-mono` / `--no-int-ck`. See [`docs/单态化.md`](docs/单态化.md).
- **Three IR optimization passes**: new `impor/irop.py` — constant folding (never folding overflow/division by zero), dead-code elimination (only side-effect-free `CONST`/`MOVE`), loop-invariant hoisting (only non-overlapping back edges). `impor ir --stats` prints an extra "folded N / dead code removed N / invariants hoisted N". See [`docs/编译管线-IR-4.7-优化.md`](docs/编译管线-IR-4.7-优化.md).
- **Long-loop performance**: the 1e8 accumulation dropped from **296.7 ms (6.8×)** in 4.6 to **71.8 ms (1.64×)** by default (keeping per-operation E1012 checks); `--no-int-ck` gives **43.1 ms (0.99×)**. **The 1.2× target was not reached with checks enabled**, and that is recorded honestly.
- **Determinism gates committed**: `tools/jitter.py` (run the same artifact N times comparing rc/stdout/stderr, catching flakiness that only appears at -O2) and `tools/verify_ir_coverage.py` (three-way comparison on 60 examples + rejection/build-failure baselines + a `nondet` classification). The latter currently reports **consistent 50 / rejected 6 / build-failed 2 / nondeterministic 2 / inconsistent 0**; `examples/grade.impor` is stable over 20 runs.
- **Positioning restated**: from "teaching language + small tools + publishable toy" to "**a deliverable small teaching language**", plus the first-screen "dimensions deliberately not competed on" table (ecosystem / type-system strictness / backend depth / performance ceiling).
- **Not done (listed honestly)**: 1.2× with checks enabled was not achieved; monomorphization does not cover strings/builtins/non-`range` `while`/`try`/class methods; the IR has no global liveness analysis or loop unrolling; mixed annotations (`int`+`float`) are unsupported.

### v4.6.0 (three gaps closed + self-hosting E1013)
- **Generic monomorphization**: `impor/monomorph.py` generates specialized `gp_<fn>_i64 / gp_<fn>_f64` instances per call-site literal type, with function bodies using native C arithmetic; the erased version is kept as a fallback. Measured: 2M calls at -O2 take 0.35 s versus 0.45 s. See [`docs/单态化.md`](docs/单态化.md).
- **Integers now have exactly one tier, int64**: `--big` is demoted to an interpreter debugging tier (`run` prints a notice, `build` exits 3); new `impor check-int FILE [--json]` statically decides "can this be delivered as int64"; the E1012 message and why/fix text is aligned across all four ends. See [`docs/整数语义.md`](docs/整数语义.md).
- **IR gains classes / exceptions / module imports**: `try/catch/raise`, `class/inheritance/fields/methods/super()`, `use/import` (reusing `clink` to splice at the AST level) all work through `impor ir --build`; concurrency builtins are explicitly rejected. See [`docs/编译管线-IR-4.6.md`](docs/编译管线-IR-4.6.md).
- **Self-hosting E1013 root cause confirmed**: the Impor-written compiler peaks at about 2.01 GB compiling itself, hitting the 2 GB address space of 32-bit PE. The self-hosting chain now runs 64-bit throughout (new `bootstrap/cc64.bat`, with inner compilation via gcc), and the B/C/D generations are byte-identical. **The O(n²) concatenation itself was not changed**, and 32-bit toolchains still fail (now with an early warning).
- **Existing defect fixed along the way: `try/catch` crashed about 46% of the time under `gcc -O2`**. Root cause: mingw-w64 expands `setjmp` into `_setjmp(BUF, __builtin_frame_address(0))`, storing the second argument as the SEH chain anchor inside `jmp_buf`, and that address is unstable at -O2 without a frame pointer, so `longjmp` died in `ntdll!RtlVirtualUnwind2`. The runtime now goes through `IMPOR_SETJMP` (mingw+x64 → `_setjmp(BUF, NULL)`), with `ctrans` and `cir` updated in sync. Acceptance: 40/40 each at `-O0/-O2/-O3`, `build` 40/40, `run` 20/20, `ir --build` 20/20.
- **Not done (listed honestly)**: monomorphization covers only `i64/f64` literal call sites (no variable type inference, no str/custom types); the IR still rejects nested `def`/`lambda` and concurrency builtins; there is no bignum on the C side.

### v3.14.0 (acceptance machinery before syntax features)
- **API baseline shipped in the package**: `tools/api_baseline.json` is distributed with releases, and `impor build`'s public surface keeps being validated against `api_frozen`.
- **Fulfilment rates no longer hand-written**: the README marker block is emitted directly by `python tools/verify_claims.py`; `--check` fails when the README or `docs/claims.md` disagrees with the script's results.
- **Whole-repo formatting locked green**: `tools/check_fmt_all.py` entered CI and the release gate; of the 228 `.impor` files in the tree, 207 are gated and all pass, while the 21 skipped are 3.11 frozen fixtures (20) and a self-hosting artifact (1); since v4.1 the same gate also validates the first-line language header — when present it must match the spec verbatim (`important<<DAY<<english("English"):`), and any variation fails. Three real defects in `fmt.py` were fixed too, and an AST comparison confirmed 108 changed files kept their semantics. Physical alias deletion and parser branch removal were completed in v4.0.0.
- **Backend policy final**: the interpreter is the single semantic definition; the C backend is a syntax subset and rejects unsupported code at compile time; old release wording in code and docs is cleared.
- **Honest exit codes**: `impor check` WARN no longer returns non-zero; a missing file prints a clean failure instead of an internal exception.
- **GUI removed from smoke tests**: `examples/snake.impor --smoke` runs 60 frames of logic without creating `Tk()`.
- **Tests**: new `tests/test_v314.py` locks the three behaviors above; `verify_claims` auto-verifies 22/22 (adding `fmt_clean`), with 2 manual acceptance items.

### v3.9.0 (64-bit entry + C backend FFI ✅ / x64 unmeasured)
- **`impor build --lib --c-source`**: produces `lib.c / lib.h / lib.def / build_msvc.bat / build_gcc.bat`, compiled into a 64-bit DLL by `cl` or `gcc -m64` on the user's machine. The bundled tcc only emits 32-bit (i386), and both `build --lib` and `sys-check` print the bit width explicitly.
- **C backend FFI**: `ffi_open` / `ffi_call` without new syntax — Windows `LoadLibraryA` + `GetProcAddress`, POSIX `dlopen` + `dlsym`; argument/return marshalling, compile-time baked allowlists, and compile-time exit 3 for unregistered libraries, more than 8 arguments, or dynamic argtypes.
- **Bit-width diagnostics**: `impor run` is 64-bit Python while `impor build` outputs 32-bit by default; before loading, the PE `Machine` field is read, and a mismatch raises `FFIArchError` with a Chinese explanation instead of being disguised as an `FFIError` signature mismatch. `sys-check` reports both interpreter and artifact bit widths.
- **`--c-source` pure library source**: the generated `lib.c` no longer contains `main`, keeping only the four export wrappers; normal exe / `--lib` still generate `main`.
- **Two rough edges**: the allowlist accepts both `,` and `;`; `FFIAccessError` / `FFIArchError` / `FFIError` are dispatched by exception class instead of all being reported as private symbols.
- **CI gate**: `.github/workflows/c-abi-x64.yml` compiles `examples/c_abi/ci_lib.impor` once on `windows-latest` with MSVC `cl /LD` and once on `ubuntu-latest` with `gcc -shared -m64`, checking that the PE/ELF is x64 with all four export symbols present.
- **Tests**: `tests/test_v39x_ffi.py` 8 cases; main regression 189 OK; conformance 100/100.
- **Unmeasured (listed honestly)**: no `cl/gcc` on this machine, so x64 `--c-source` compilation and `cl demo.c lib.lib` are only verified by GitHub Actions; whether MSVC accepts the GNU statement expressions `({ ... })` generated for complex export functions is unverified.

### v3.8.4 (semantic honesty + C backend try/catch ✅ / B–E not delivered)
- **Silently dropped semantics fixed**: `yield` and `with` entered the keyword table and are rejected directly in statement position; default arguments, varargs and optional parameters are rejected at parameter parsing; list/dict comprehensions are rejected at the literal stage. All report "not implemented yet (planned for v3.9)" and exit 2, instead of quietly executing unimplemented features as null.
- **C backend `try/catch/finally`**: `setjmp` jump stack + `g_jmp_n` push/pop, with the catch variable bound to `rt_err_obj()`; division by zero in `rt_div` / `rt_idiv` becomes `rt_throw`, so errors are catchable. Measured: catch prints `CAUGHT ZeroDivisionError division by zero`, and `exit(7)` returns 7.
- **Tests**: new `tests/test_v384.py` locks the exit code 2 and message text of five classes of unimplemented features, and really builds/runs an exe containing try/catch.
- **Not delivered (listed honestly)**: group B (default parameters/varargs, real generators, comprehensions, with), group C (type stabilization/container element types/null safety), group D (std/net, std/sql, public index), group E (5 real benchmarks) are all unimplemented; this version delivered only "semantic honesty + C exceptions", with the route set for v3.9.

### v3.8.3 (gate credibility + C ABI v2 ✅ / MSVC linking unmeasured)
- **imporc gate fixes**: `fileread` strips the UTF-8 BOM uniformly; `gen_block()` accepts single-line and multi-line `{}` blocks; syntax failures and tcc failures exit(1) without producing artifacts. All three have regression tests, so "reports an error but exits 0" is gone.
- **PyQt6 skip condition**: `TestKernel3Preview` now skips based on whether `import PyQt6` succeeds, so a missing PyQt6 no longer runs and fails.
- **C ABI v2**: new `impor_free_str()`; string return values are allocated by the DLL and the caller must free them. Type mapping gains `size_t → size_t` and `handle/ptr → void *` for opaque handles and struct-by-pointer passing; the header adds `<stddef.h>`, and the `.def` export table includes `impor_free_str`.
- **Measured**: with tcc, a demo links and calls `size_t` both ways, round-trips a `void *` handle, and returns two strings released separately, printing `add=5 / greet1=Hello, A / greet2=Hello, B / twice=42 / handle=00001234`.
- **Not delivered (listed honestly)**: no `cl.exe` / `lib.exe` / `link.exe` on this machine, so MSVC `.lib` linking is unmeasured; caller-provided buffer string APIs and strongly typed pointers to named structs are unimplemented.

### v3.8.2 (first C ABI + release path consolidated ✅)
- **`export func` → `.dll + .h`**: `impor build --lib lib.impor -o lib.dll` produces `lib.dll`, `lib.h` and `lib.def` together. The header carries `extern "C"` and symbols use the `impor_` prefix; the type mapping is `int→long long`, `float→double`, `bool→int`, `str→const char *`.
- **Measured C calls**: the bundled tcc compiles `demo.c` linked directly against the DLL, printing `add(2, 3) = 5` / `greet = Hello, Impor` / `half = 3.5`. Example and reproduction commands in `examples/c_abi/`.
- **The C backend was then called the only release channel (that policy is abolished)**: `impor build` produces exe or DLL; `impor run / repl / run-dbg` are development-time execution and debugging only; `impor compile` (Impor → Python) is demoted to development compatibility; `imporc` is only an internal consistency probe.
- **Explicit boundaries**: only top-level `export func`; parameters and returns must be explicitly annotated as `int/float/bool/str/void`; default parameters, varargs, generics, class-method exports and `async` exports all error out. MinGW `gcc -L. -lx` needs a `.dll.a`, and with no gcc/dlltool on this machine it is unmeasured.
- **Formatting fix**: `impor fmt` no longer splits the return arrow `->` into `- >`; `examples/c_abi/lib.impor` is fmt-clean.
- **Tests**: new `tests/test_v382.py` covers DLL/header generation, real C linking and calls, and errors for unannotated types and missing exports.

### v3.8.1 (consistency patch: relocatable artifacts, type checks, imporc arguments ✅)
- **Build artifacts detach from the repository**: the transpiled header no longer hard-codes `from impor.runtime import *`. At startup the artifact tries `IMPOR_HOME`, the install root at compile time, the artifact directory and its parent, and the current directory, injecting `sys.path` once it finds an install root containing `impor`; only if all fail does it exit with code 3 saying "runtime not found" and a fix command, instead of a bare `ModuleNotFoundError`. This fixed the root cause of `test_*_transpile` failing as soon as a clean copy moved directories.
- **Type annotations are no longer merely parsed**: `run` / `run-dbg` / `compile` / `build` call `typecheck.check_source` after parsing and report `[FAIL] type` for statically decidable literal assignments and function return types, aborting with exit code 2. Still lightweight: no generics, no flow analysis, and the interpreter keeps dynamic semantics at runtime.
- **`imporc` really reads argv**: the C runtime main injects `argc/argv`, so `args()` works in the C backend; the self-hosting main flow reads process arguments first and falls back to `imporc_args.txt` only when there are none. `imporc <script> -o <output>` really writes the named file; a missing `-o` value, unknown arguments and a missing script all error clearly and return 2, instead of "ignore arguments, compile itself, exit 0". `imporc`'s `c_runtime.c` and tcc are now located relative to the executable's directory, so it works from any current directory.
- **Docs and fmt aligned**: `docs/写法规范.md` rewritten from `impor fmt`'s actual output (`def`, `while true`, `var`; both `set` and bare assignment preserved); `docs/语言规范.md` converges the version line and unifies "Chinese keywords removed since v5.2, only Chinese identifiers retained"; the two no longer contradict each other.
- **Not delivered in this version (explicit boundaries)**: `yield`, comprehensions, default parameters/varargs, `with`; C backend `try/catch`, threads/atomics, `.dll` exports. They are roadmap items and 3.8.1 does not pretend to have them.
- **Tests**: new `tests/test_v381.py` covers artifact relocation, the type gate, and `imporc` arguments and error branches; full results in the release record.

### v3.8.0 (workspace 2.0 + kernel 3.0 preview ✅ / main kernel not replaced)
- **Multi-root workspaces**: `.imporproj`'s `roots` can be added and removed; both the explorer's `＋/－` header controls and the context menu work, and adding/removing a root rebuilds the project index and refreshes the tree. The primary root is protected so switching workspaces cannot lose configuration.
- **Workspace trust**: new global `trusted_workspaces`, a restricted-mode banner and "Trust this workspace". When untrusted, only terminal/tasks, run, build and project plugin loading are blocked; open, browse, search and edit still work. Trust state is written to `~/.impor_studio.json`.
- **Cross-root search**: project-wide search supports multiple roots, validating path containment per root and de-duplicating overlapping roots; the search UI uses `workspace_roots` directly.
- **Layout and session restore**: saves/restores window geometry, sashes, the main/split tab groups, the active tab, and per-file cursor line/column and scroll position; old `tabs`/`folds` configs remain compatible.
- **Kernel 3.0 preview**: new `impor/kernel3.py`, a PyQt6 `QPlainTextEdit` in its own window with line numbers, current-line highlight, Impor syntax highlighting, minimap, `Ctrl+Alt+↑/↓` multi-cursor, same-column multi-cursor, multi-cursor typing/deletion, smooth scrolling and native Qt IME; a 10.4 MB / 100k-line file opens headlessly in about 2.3–2.8 s.
- **Empty by default**: new tabs no longer inject the `// 新脚本` / `print("你好，Impor!")` template.
- **Boundaries**: kernel 3.0 is a first-stage PoC and does not replace the existing Tk pane; it has no LSP, debugging, Git, AI, plugins, project tree or theme following, and no Monaco/WebView2 or QScintilla. No syntax changes in this version.
- **Tests**: `tests/test_v380.py` 7 items pass; workspace, session restore and the 10 MB kernel smoke test pass; the full `run_tests.py` is **667/667 passing** (888.298 s).

### v3.7.8 (defer, C backend pipes, capability-gap roadmap ✅ / other directions only started)
- **defer**: supports `defer { ... }`, `defer:` indented blocks and `defer` followed by an indented block on the next line; executed LIFO on function/module exit, triggered by normal return, exception exit and `exit`. `defer` remains a soft keyword, so `var defer = 1` is unaffected.
- **defer boundaries**: supported in the interpreter, the fast execution path and Python transpilation; `return/break/continue` are forbidden inside a `defer` body, and the C backend reports "defer block (not supported by the C backend yet)" instead of silently skipping; `imporc` remains the v3.3 syntax subset.
- **C backend pipes**: `x |> f(a)` degrades to `f(x, a)` and `x |> f` to `f(x)`, recursively for chains; verified identical output in a standalone exe.
- **Roadmap**: new `docs/语言能力差距与路线图-3.7.8.md`, spelling out gaps versus C / Python, four-end inconsistencies and a phased plan.
- **Spec correction**: no longer claims the C backend supports `try/catch/finally`; `defer` semantics and boundaries documented.
- **Not delivered**: `with`, `yield`, default parameters/varargs, destructuring iteration, half-open ranges, `guard`; C ABI/library export, threads/atomics, LLVM; editor workspace 2.0, AI per-hunk accept/reject, LSP call hierarchy / code action. These are future goals and 3.7.8 does not pretend to have them.
- **Tests**: `tests/test_v378.py` 11 items pass; full results in the release record.

### v3.7.7 (safe cross-file replace, descending for, AI output budget ✅ / other editor and language items not delivered)
- **Unsaved buffers optionally included in replacement**: project-wide search gained "include unsaved buffers (they will be saved)". When checked, dirty files participate with the editor's full buffer text, preventing "stale disk content overwriting unsaved edits"; when unchecked, buffers are not read and dirty files stay unselectable.
- **Second confirmation and unified save**: preview before replacing, with a transactional backup; if dirty files are selected, an extra confirmation says "unsaved changes will be saved too and the editor reloaded". After replacing, normal and chunked tabs reload by actual written path (virtual tabs via `reload_from_disk()`), clearing dirty flags.
- **Descending for**: `for i = 5; i > 0; i--` and `for j = 3; j >= 1; j--` now work, producing `5 4 3 2 1` / `3 2 1`; `i--` with `< / <=` and `i++` with `> / >=` error at parse time to prevent infinite loops.
- **AI token budget**: AI settings gained "output limit" (64–8192, default 1200) written into the request as `max_tokens`; `normalize_config()` clamps the range and falls back to 1200 on invalid values.
- **Not delivered**: AI per-hunk accept/reject, debug watch / variable modification / attach / background graphics panel, LSP call hierarchy / code action / incremental semantic tokens, `defer` / `with` / `yield`, workspace trust. They remain goals for later versions and are not claimed here.
- **Tests**: `tests/test_v377.py` 5 items pass; full results in the release record.

### v3.7.6 (large-file settings, cross-chunk replacement, AI streaming ✅)
- **Large-file settings UI**: editor settings gained a threshold (256–65536 KB, default 2000) and an opening mode (auto-chunk / always open whole / ask on open); `large_file_kb` / `large_file_mode` persist and take part in settings sync, with defaults restoring to 2000 / auto.
- **Cross-chunk find**: `find_next()` / `find_all()` in chunked editing now search the full line list; a hit outside the current chunk jumps and selects it, wrapping from the start when nothing is found. `find_all()` only tags hits in the current window, avoiding coloring all 260k lines.
- **Cross-chunk replace**: the find bar gained "cross-chunk replace", doing a literal case-insensitive replace over the whole file; it flushes the current window first and refreshes afterwards, marking the file unsaved. Regular whole-file tabs suggest `Ctrl+Shift+F` project-wide replace.
- **AI streaming**: new SSE streaming requests, concatenating `delta.content` from `data:` lines, ending on `[DONE]` / EOF; non-SSE responses fall back to whole-JSON. A streaming window with "Cancel" appears during requests; cancel throws `AICancelled` and shows "cancelled"; fix / tests still wait for the complete result before the diff preview.
- **AI settings**: new "streaming output" toggle, on by default; turn it off when the server does not support it.
- **Tests**: `tests/test_v376.py` 13 items pass; full results in the release record.

### v3.7.5 (large-file editing and an optional inline AI assistant ✅)
- **Large files chunked by default**: files over `large_file_kb` (default 2 MB) enter `VirtualLargeFilePane` automatically, where the Tk Text holds only the current window (up to 3000 lines by default, adaptive to average line length, about 220k characters per window), while line numbers and saving remain absolute for the whole file; no more asking every time.
- **Viewport-only highlighting + background parsing**: tags are applied only to the viewport ±80 lines, with 90–110 ms scroll debouncing; symbol parsing runs in a daemon thread cached per window and applied on the main thread, never re-parsing the same window.
- **10 MB measured**: 11,685,459 B / 262,146 lines — read 0.037 s, first window 0.146 s, chunk switch 0.004 s, viewport highlight 0.006 s, full-text fetch 0.033 s; only 3000 lines live in the Tk Text. These are single-machine cold-start figures, not a guarantee for every machine.
- **Optional AI assistant**: the command palette gained "AI explain selected code", "AI fix selected code (diff preview)", "AI generate tests (diff preview)" and "AI assistant settings (off by default)"; defaults are `enabled=false` + `privacy_ack=false`, so nothing is sent until both are confirmed and a key is configured.
- **Selection only**: requests carry only the current selection (default cap 12,000 characters, truncated beyond), the file's basename and the language name; never the whole file, workspace paths or terminal output. The API key is used only in the `Authorization` header and never enters the model content.
- **OpenAI Chat Completions compatible**: endpoint / model / key are configurable, `IMPOR_AI_API_KEY` takes precedence, and only https or local http is allowed. Fix and test results go into the existing unified diff preview; nothing is written to the selection or a new tab until "Apply changes" is clicked.
- **Tests**: `tests/test_v375.py` 18 items pass; 631 items OK overall (542.250 s).

### v3.7.4 (editor debugging and LSP capabilities ✅)
- **Complete DAP breakpoints**: `setBreakpoints` supports `condition`, `hitCondition` (`5` / `%5` / `>=3` / `>3` / `<=3` / `<3` / `==3` / `!=3`) and `logMessage`; logpoints interpolate `{}` and no longer pause; conditional and hit-count semantics match between VS Code and Studio.
- **Exception breakpoints**: `exceptionBreakpointFilters` offers "uncaught exceptions / all exceptions"; the interpreter calls back at the throw site and DAP sends `stopped(reason=exception)`; Studio keeps its existing "pause on exception" toggle.
- **Six LSP features**: `semanticTokens/full` (sharing Studio's `analysis` symbol table), `foldingRange` (indented blocks / import region / block comments), `inlayHint` (types of unannotated literals), `codeLens` (reference counts, invoking `impor.showReferences`), `documentHighlight`, `prepareRename`. The VS Code extension gained the references command.
- **Unified analysis**: `semantic_symbol_map` prefers `impor/analysis.py`'s real scoped symbol table and falls back to lightweight regex while parsing or on unclosed syntax; `test_v323`'s `struct`/`exception`/module contracts are unchanged.
- **Command palette**: grouped by file/edit/navigation/run and debug/test/Git/tools, prioritizing recently used and context-relevant commands (with a selection, while debugging, with a file open); duplicate shortcuts flag conflicting commands; the original fuzzy search by name still works.
- **Tests**: `tests/test_v374.py` 16 items pass; the large-file kernel rewrite and online AI assistant are not included.

### v3.7.3 (native numeric fast path ✅)
- **`impor build --fast`**: pure-integer scripts generate unboxed C (`long long`), compiled by the bundled tcc `-O2` into a standalone exe; explicitly opt-in, with default builds unchanged. `--fast-native` is an alias and `--no-fast` turns it off explicitly.
- **Coverage and rejection**: integer variables/assignment/compound assignment, `while`, `if/elif/else`, top-level functions, `return`, `print`, `min/max/abs`, `+ - * %`; comparisons and `and/or/not` only inside conditions, never stored as booleans or printed (avoiding True/False versus C's 1/0). Floats, string operations, containers, classes, exceptions, nested functions and `for` produce clear errors (exit code 3) with no silent degradation. Variables are int64 and wrap on overflow; `%` follows Impor's sign convention and `% 0` errors out.
- **Benchmarks**: `benchmarks/bench_native20.py` versus CPython 3.11.5 on the same source — three pure-integer loops at 73.33x / 58.71x / 89.87x, gate PASS; modulo 8.90x and recursive fib 7.87x as diagnostics showing where the 20x claim stops applying.
- **Tests**: `tests/test_v373.py` 9 items pass; the build cache distinguishes fast/full, and fast-path compilation adds `-O2`.

### v3.7.2 (keyword convergence ✅)
- Empty reserved words demoted; `static` / `readonly` / `async` / `await` / `this` / `defer` became soft keywords usable as ordinary identifiers.
- Synonym spellings converged to `def` / `elif` / `match` / `while` / `var`; aliases still parse but are marked deprecated, and `impor fmt` and LSP completion only suggest the primary forms.

### v3.2.3 (five editor upgrades ✅)
- **Symbol-level semantic highlighting**: `semantic_symbol_map` builds mappings for parameters / locals / functions / classes and structs / exceptions / modules; `highlight()` applies `sem_var`, `sem_param`, `sem_module`, `func`, `cls` per category, infers `sem_field` for `obj.field`, with colors added to all three themes.
- **Asynchronous debounced diagnostics**: a 300 ms debounce after edits, with a background daemon thread doing only `_collect_lint` computation and results returning through `queue.Queue`; stale generations are discarded; each pane keeps its own problem markers so switching tabs never mixes files; saving and explicit checks stay synchronous.
- **Coverage inline in the gutter**: green hit / red miss bars in the line-number gutter, red underlines for errors and yellow for warnings; the coverage payload carries a header offset so the Treeview aligns with the gutter; a new "jump to next uncovered" command.
- **Git three-way merge editor**: `split_conflict_markers` supports merge and diff3; `git show :1/:2/:3` + `git merge-file --diff3` produce BASE / OURS / THEIRS columns with per-hunk adoption of either side; syntax validation before saving, atomic write-back, optional `git add`.
- **Plugin manager**: local plugin discovery, folder / ZIP installation, persisted enable state, meta version and permissions, uninstall and reload; the manager window lists state / name / version / permissions / path, with double-click toggling.
- Tests: `tests/test_v323.py` 10 unit tests pass; `_gui323.json` verifies five items in real Tk; `_git323.json` verifies a real Git conflict in a temporary repository.

### v4.2.0 (P0: dicts / slicing / closures / module values / table-driven tests / unified diagnostics ✅)
- **Dicts across three ends**: `{k: v}` literals, `d[k]` reads and writes, `d.keys()/values()/items()/get()/has()`, `for k in d` iterating keys, deep comparison `==` between dicts and arrays; the interpreter, C backend and imporc self-hosting compiler produce line-identical output for the same 12-line sample.
- **Slicing across three ends**: arrays and strings with `a[1:5]`, `a[-2:]`, `a[::2]`, `s[1:4]`, supporting negative indices, out-of-range clipping and negative steps; dict slicing is rejected with an explicit `TypeError`.
- **Nested functions / closures**: a `func` inside a function body can capture outer variables, `nonlocal set` mutates them and `global set` mutates globals; functions can be passed as arguments, returned and stored. The C backend implements this with "a standalone C function + a `Val*[]` environment + boxed outer variables", and imporc boxes all locals in sync, preserving state across repeated calls. `examples/closures.impor` produces identical output across the interpreter, Python transpilation, C backend and imporc.
- **Table-driven `expect()` assertions**: `expect(actual, expected, label)` lands in the interpreter, Python transpilation, C backend and imporc, with the unified failure message "label: expected X, got Y"; both `assert` and `expect` count toward the assertion total.
- **`impor test` isolation**: each test file runs in its own temporary directory (`IMPOR_TEST_TMP` sets the path), with new `--no-isolate` / `--keep` / `--filter` and a summary reporting the assertion count.
- **Unified error codes**: runtime error first lines carry `[E1001]`…`[E1099]`, with the same numbering across interpreter / C backend / imporc.
- **Call stacks**: uncaught errors print a "call stack (top down)" after the four-part message; after a `try/catch` catches it nothing is printed and the process continues; C backend division-by-zero and index messages now match the interpreter's `division by zero` / `list index out of range`.
- **Module objects as values (C backend)**: after `import m as mod`, a module can be assigned, passed, printed and compared; the C backend carries it in a runtime `V_MODULE` (`Mod{name, attrs}`) whose attribute table maps "export names → functions/top-level variables", with `mod.f(..)` dispatched dynamically, `mod.v` reading variables, `type_of(mod) == "module"` and printing as `<Impor 模块 名>`, matching the interpreter. `tests/test_v42_module.py` (4 items) covers the interpreter, C backend and imporc (imporc inlines single-level `import` at compile time).
- **New regressions**: `tests/test_v42_dict.py` (8), `tests/test_v42_diag.py` (5), `tests/test_v42_closure.py` (4, four paths), `tests/test_v42_module.py` (4); `tests/test_impor.py` 183 items pass.
- **Known boundaries**: imporc supports single-level `import mod [as m]` and modules as values (compile-time inlining + runtime `V_MODULE`), but not `from ... import`, package paths or nested imports; nesting deeper than two levels and self-recursive closures report `UnsupportedFeature` clearly; imporc's call stack records function names but not line numbers.

### v4.1.0 (language core completed + writable private registry ✅)
- **C backend supports module imports**: `import m`, `import m as mm`, `from m import a`, `from m import a as b`, `from m import *`; at compile time `impor/clink.py` splices module code into the main program, trimming unused functions/classes/variables and unreachable dead code by actual references. Module-internal symbols are renamed to `__m_<module>_<symbol>`, so `std.algo` and `std.text` functions with the same name can be imported together; relative imports, `__pkg__.impor` and `std.*` package paths all work. C backend artifacts remain standalone exes with no Python dependency.
- **`type_of` builtin**: unified across all four paths — interpreter, Python transpilation, C backend and imporc; `type_of([1,2]) == "list"` and objects return their real class name (e.g. `"Point"`). The C runtime `rt_type` gained class display names, so imported class names are not polluted by internal renaming.
- **`std.collections.flatten`**: recursively flattens nested arrays, `flatten([1,[2,3],[4,[5]]]) → [1,2,3,4,5]`, identical in interpreter and C backend.
- **imporc nested `switch`**: an indentation stack for switches fixes inner switches consuming the outer indentation baseline (branch corruption and a leaked closing `DED`); the nested sample prints `aa / b / z`.
- **Writable private registry**: deterministic `impor pkg pack`, `impor pkg publish` (directory or zip, automatic `index.json` update, `--force` for an existing version), `impor pkg outdated` and `impor pkg prune`; HTTP registries use `PUT` + Bearer.
- **Version and extension**: `4.1.0` synced to the Python package, `pyproject.toml`, imporc's version print and the VS Code extension; `impor/imporc.exe` rebuilt (8 MB stack + icon).
- **Regressions**: new `tests/test_v52.py` (5 items) and `tests/test_v53.py` (8 items); the full `run_tests.py` is **536/536 passing** (490 s), conformance 23/23 byte-identical, and the self-hosting B/C/D generations are byte-identical.

### v3.10.0 (ecosystem closed loop: dependency locking / private registry / marketplace publishing ✅)
- **Dependency locking**: `impor.lock` upgraded to v1.1, recording direct and transitive dependencies, sources, 12-character directory hashes, full `dir_sha256`, archive `sha256`, constraints and `requires`; `impor pkg install --frozen` restores and re-verifies strictly, while `pkg lock --check` / `pkg check` detect drift.
- **Private registries**: `[registry] url` + `token_env` (default `IMPOR_TOKEN`), overridable via `IMPOR_REGISTRY`; `index.json` + zip + mandatory sha256; supports `name` / `name@version` / `name=constraint`, Bearer token auth, and `pkg registry` never echoes the token.
- **Integrity**: downloads are hashed before extraction and path traversal is rejected; a package name/version that disagrees with the index is refused.
- **Marketplace publishing**: the extension gained `LICENSE`, a 128×128 icon, `CHANGELOG.md`, `.vscodeignore`, `PUBLISH.md` and a GitHub Actions release workflow; `vscode-languageclient` became a runtime dependency; `vscode-impor-3.10.0.vsix` was packaged (322 files, about 471 KB).

### v3.9.0 (ecosystem and toolchain: standard library / fmt / LSP / lint ✅)
- **New `std.algo` library**: `sorted`, `sorted_desc`, `index_of`, `bsearch`, `min_index`, `max_index`; a single `use std` injects text / mathx / collections / algo.
- **Standard library extensions**: `std.text` gained `pad_left` / `pad_right` / `index_of` / `count_sub` / `split_lines` / `is_blank`; `std.collections` gained `find` / `find_index` / `take` / `drop`. New functions use only builtins shared by all three ends, so the interpreter and Python transpilation produce identical output.
- **`impor fmt --max-line N` real wrapping**: overlong calls/arrays wrap inside brackets at top-level commas with arguments indented one level; wrapping is idempotently reformattable and spacing such as `var arr = [` stays correct.
- **LSP formatting**: new `textDocument/formatting` / `rangeFormatting`, so VS Code's format-on-save reuses `impor fmt` directly; `Impor: 格式化当前脚本` now goes through LSP.
- **`impor lint --fix`**: automatically removes unused imports and prefixes unused variables with `_`; `[lint]` configures `max_function_lines` / `max_function_statements` / `magic_number_repeats` / `short_name_whitelist` / `enum_exhaustive`; `--style` adds an enum exhaustiveness hint.
- **imporc switch**: supports binding patterns `case v` and `Color.MEMBER` constants; conformance gained `23_switch_match.impor`. Known: `imporc` does not support nested switch yet.

### v3.8.0 (language usability batch 2: enum / lint / fmt ✅)
- **`enum`**: `enum Color { RED, GREEN, BLUE }` or an indented block; members auto-increment, explicit integers are allowed (`MEDIUM = 5`), and `Color.RED` can be compared directly or used in `switch`. Desugared to integer constants at parse time, keeping the keyword total at 120.
- **Three ends + self-hosting**: the interpreter, Python transpilation, C backend and `imporc` produce identical output for the same enum sample; conformance gained `22_enum.impor`, 22/22 green.
- **lint readability hints**: `impor lint --style` (or `--readability` / `impor.toml [lint] style = true`) adds hints for short names, repeated magic numbers and long functions; all are hint-level and off by default to avoid false positives.
- **fmt brace-block indentation**: statements inside `func f() { ... }` and the closing brace align correctly; extra spaces after an opening bracket and lost spaces before `+` at string ends were fixed too. Comments, multi-line strings and semantics are preserved.
- **New regressions**: `tests/test_v49.py` (21 items) covers four-path enum behavior, `Color.X` patterns in `switch`, enum syntax errors, the three lint rules, and fmt indentation/comments/semantics/idempotence/dict-key colons.

### v3.7.0 (systems core batch 1: struct ✅)
- **`struct` field-record types**: `struct Point` with `var x = 0` / `var y = 0` in an indented block; `new Point(3, 4)` passes arguments in field declaration order and fields are readable and writable. This removes the boilerplate of "writing a class just to hold a few fields".
- **Parser desugaring**: `_parse_struct` turns a struct into a `ClassDef` with an automatic `__init__`, reusing existing class semantics; recognized as a soft keyword (`var struct = 1` is unaffected), keeping the keyword total at 120. Empty fields, duplicate fields and non-field statements produce clear syntax errors.
- **Three ends consistent**: the interpreter, Python transpilation, C backend (`impor build`) and self-hosting compiler (`imporc`) produce identical output for the same sample; imporc gained struct branches (indented block / brace block) and `m_<name>___init__` generation.
- **C backend multi-argument fix**: tcc reports `index too large` for `(Val[]){...}` compound literals whose elements are initialized by function calls (reproducible with 2+), which was exactly why two-argument `__init__` / `new Point(3, 4)` crashed in the C backend. Now a statement-expression temporary array is passed instead, synced across `new` / method calls / `super()` in `ctrans.py` and `imporc.impor`.
- **New regressions**: `tests/test_v46.py` (6 items) — four-path identical output plus errors for illegal statements inside a struct body.
- **conformance extended**: new `conformance/cases/21_struct.impor`, 21/21 byte-identical across three backends.
- **Sync**: the four version sources → 3.7.0; `imporc` rebuilt; `docs/语言规范.md` gained section 6.1.

### v3.6.0 (language constitution P2: human-friendly diagnostics ✅)
- **Goal**: errors upgraded from "position + one-line hint" to a unified four-part structure — **where + what + why + how to fix**.
- **Single renderer**: `render_diagnostic()` in `impor/diagnostics.py` became the diagnostic hub, shared by the CLI (`run` / `run-dbg` / `check` / `lint` / `test` / `compile`), the REPL, LSP and the editor's output panel.
- **Syntax errors**: the original first line `语法错误: 第N行 列M:` is kept (zero breakage for existing scripts and tests), followed by "why / fix", one line of context before and after, and a caret underline at the exact column (Chinese counted as double-width).
- **Runtime errors**: `运行错误: 第N行 列M: NameError: ...`; matched against a knowledge base by exception name (undefined name, argument count, not callable, division by zero, index out of range, type mismatch, const read-only, assertion failure, recursion too deep, import failure, missing attribute, scope, operator, lvalue, C backend limits — 20+ rules), with a generic fallback rather than omitted sections when nothing matches.
- **Color**: decided automatically from `sys.stderr.isatty()`, with VT enabled on Windows consoles; `IMPOR_COLOR=always|never` forces it and `NO_COLOR` disables it; piped / redirected output is clean plain text so scripts consuming it see no side effects.
- **LSP**: syntax diagnostic `message` appends "why / fix"; unused variables/imports get targeted suggestions; positions stay unchanged for completion, goto and rename.
- **`impor lint`**: warnings and errors gain an indented "fix:" line, while the machine-parsable `file:line:column [level]` prefix is unchanged.
- **New regressions** `tests/test_v44.py` (22 items): knowledge-base hits, four-part structure, context snippets, color switches, real CLI / REPL / LSP runs.
- **Sync**: the four version sources → 3.6.0; `imporc` rebuilt from the new seed; `docs/语言规范.md` gained section 22; `docs/新手教程.md` gained section 15.4.
- **Splash screen (added in v3.6)**: new `impor/splash.py` shows a hand-drawn "IMPOR IS COMING" splash before the GUI editor opens — progress bar, three status lines, a `v3.6.0` label, fading out into the main window after about 1.15 s; click / Esc / Space skips it and `IMPOR_NO_SPLASH=1` disables it entirely (for automated screenshots).
- **Known boundary**: the C backend still maps runtime errors back to Impor line numbers via `/*@L<line>*/` markers, so macro expansion or multi-line expressions may resolve to the nearest preceding marker.

### v3.5.0 (language constitution P0+P1: spelling convergence + doc comments ✅)
- **Goal**: turn five design principles into executable standards — one recommended spelling per intent; documentation bound to code.
- **P0 spelling convergence**:
  - New **`docs/写法规范.md`**: the single "recommended spelling table", covering 12 intent classes: statements / output / variables / conditions / loops / functions / classes / exceptions / operators / Chinese spellings / comments / modules.
  - **New syntactic sugar frozen**: no new synonym spellings from v3.5 on; the 12 classes from v3.4 are demoted to a "compatibility layer" (they run, they do not expand, they are not recommended).
  - New **`impor lint --style`** (or `[lint] style = true` in `impor.toml`): reports each compatible spelling with its single recommended form, all at `[hint]` level, **never affecting the exit code**, suppressible with `# impor-lint-ignore` / `[lint] disable`.
  - Nothing removed: all 34 v3.4 cases and existing examples still pass; real retirement is left for a v4 evaluation.
- **P1 doc comments**:
  - Lexer: a whole-line `##` produces a `DOC` token (plain `#` behaves as before; trailing `##` and `##` inside parenthesized continuations remain ordinary comments).
  - Parser: consecutive `##` lines merge and bind to the next statement (`func`/`def`/`class`/`exception`/`var`/`const` and class methods), stored in the AST node's `doc` attribute; all three ends dispatch on `type(node)` and never read `doc`, so execution semantics are unchanged.
  - Symbol table: `Symbol` gains a `doc` field; `impor lint` / goto / rename behavior unchanged.
  - LSP: `textDocument/hover` appends doc comments (as a quote block) after the signature and type description, putting docs and code in one place.
  - New command **`impor doc FILE [-o API.md]`**: generates Markdown API docs from `##` comments (organized module → functions/classes → methods, UTF-8 + LF).
  - Editor: `##` doc comments get their own color, distinguishable at a glance from ordinary comments; `impor fmt` preserves doc-comment lines verbatim.
- **New regressions** `tests/test_v43.py` (19 items): lexing/parsing/interpreter/C backend exe/LSP hover/`impor doc`/`lint --style`/fmt fidelity/keywords still 120.
- **Sync**: `docs/语言规范.md` gained section 20 (doc comments) and section 21 (spelling convergence); the four version sources → 3.5.0; `imporc` rebuilt from the new seed.
- **Known boundary**: `imporc` still works on the v3.3 syntax subset and does not understand `##` doc comments (scripts with doc comments go through `impor run` / `impor build`); doc comments are plain text and Markdown structure is not parsed.

### v3.4.0 (syntax tolerance layer: more spellings, fewer errors ✅)
- **Goal**: allow several spellings per intent so common typos no longer break parsing of an entire file. Every new spelling **degrades to existing AST nodes** in the lexer/parser, so the interpreter, Python transpilation and C backend (`impor build` standalone exe) behave identically; the keyword total stays 120 and semantics are unchanged.
- **Statements**: `print "hi"` (parentheses omitted), `;` statement separators (extra semicolons ignored), single-line block bodies `if x: a(); b()`, type annotations `var x: int = 5` / `def f(a: int) -> int` (lightweight static checking at the `run/compile/build` entry point since 3.8.1, no longer discarded after parsing), `var x` without an initializer, `x := 1`, `x++`/`--x` (including `arr[i]++`, `obj.n--`), `&&` / `||` / `<>`.
- **Blocks and conditions**: `if x then { }` / `if x 则 { }`, `unless x { }` (Chinese `除非` synonym).
- **Loops**: `for i = 0; i < 3; i++` (C-style counting loop, `<=` inclusive), `for i in 1..5` (inclusive range), `for each x in list`, `for x of list`, `do { } until cond` / `do { } while cond` (degraded to a flag variable + while, the body appearing once, with `continue` still re-evaluating the condition).
- **Functions/classes/calls**: `func f a, b { }` without parentheses, `class B extends A`, `new Box` without empty parentheses, `super.m()` equivalent to `super().m()`.
- **Exceptions and continuations**: `catch { }` without an exception variable, `catch (e) { }`; a newline inside unclosed parentheses/brackets no longer ends the statement (`add(1,\n 2)`, multi-line array literals).
- **Chinese soft aliases**: `打印` / `输出` → `print`, `然后` / `则` → block introducers, `除非` → `unless`, `每个` → `each`, `继承` → `extends` (rewritten to ordinary identifiers in the lexer, so they cannot also be used as variable names).
- **C backend**: `Block` statement generation added; global/local symbol collection recurses into blocks and loop bodies (fixing `undeclared` for new variables in `do` blocks). Number scanning no longer splits `1..5` into `1.` and `.5`.
- **New regressions** `tests/test_v42.py` (32 items): dual verification through the interpreter and a real C backend exe.
- **Known boundary**: `imporc` (the self-hosting compiler) still works on the v3.3 syntax subset — use `impor run` / `impor build` / `impor compile` for tolerant spellings; type annotations are not checked; default parameter values and varargs are not supported yet.

### v3.3.0 (consistency convergence + cross-backend conformance ✅)
- **No new features in this version**: only "three-end inconsistency" and "places that crash". All 10 P0/P1 items landed and were verified one by one.
- **① `input()/inputstr()` default arguments**: probing confirmed v3.2 already had them (`builtin_input(prompt="")` / `builtin_inputstr(prompt="")`), so no change was needed.
- **② `args()` opened up**: probing confirmed `main` already wires argv (`python Impor.py run script aa bb` → `ARGS= ['aa','bb']`), so no change was needed.
- **③ Unicode `len`/indexing by character**: `impor/c_runtime.c` gained `rt_u8len` (counting UTF-8 code units), `rt_u8_at` and `rt_index` (negative indices and out-of-range errors); `rt_len` / `rt_strcut` switched to character offsets; `ctrans.py`'s `IndexGet` emits `rt_index`; `parser.py` allows subscripting string literals directly (`"你好"[1]` was previously misparsed as a second argument to `print`). Before/after: `len("你好")` 6→2, `"你好"[1]` garbage→`好`, `strcut` garbage→`好世`.
- **④ Unified numerics (int64)**: the C runtime `rt_ck_add/sub/mul` performs LLONG bounds overflow detection, reporting `整数溢出：超出 64 位有符号整数范围`; `rt_neg` gained an LLONG_MIN check; `rt_isnum/rt_num/rt_int` include `V_BOOL`. `9223372036854775807 + 1` changed from silently wrapping to `-9223372036854775808` into a clear error.
- **⑤ Three semantic alignments (interpreter as the reference)**: `1 == true` → `true` (booleans participate in numeric comparison); `1 + "a"` → `TypeError: 不能将字符串与数字相加（请用 str() 显式转换）` (no more implicit concatenation into `1a`); `"ab" * 3` → `"ababab"` (`rt_str_repeat`, empty string for counts ≤ 0, memory error above 200 MB).
- **⑥ Explainable `gc()`/`mem()` semantics**: `MemoryManager` gained `last_freed` / `freed_total`, and `stats()` gained `freed`/`freed_total`/`live_scope`; `report()` and `gc()` state explicitly that "list/dict/str are freed immediately by CPython reference counting and do not enter live sampling, so an unchanged live count after `set x = 0` is normal; gc() handles reference cycles and interpreter caches".
- **⑦ `conformance/` three-backend byte comparison**: 100 scripts in `conformance/cases/` + `conformance/run_conformance.py` (interpreter / C backend / self-hosting compiler, byte-comparing stdout, non-zero exit on failure with `--ci`) + `conformance/README.md`; wired into `tests/test_conformance.py` (run by `run_tests.py` and GitHub Actions, auto-skipped off Windows) and the Windows job in `.github/workflows/ci.yml`, and used as a release gate. The first run caught 4 real inconsistencies: imporc missing the `div`/`type` builtins, unsupported `set arr[i] = v` subscript assignment, and string subscripting going through the old `rt_arr_get`. After fixing imporc, 23/23 were green, extended to 100/100 in 3.6.17.
- **⑧ C compile failures translated into Impor diagnostics**: `ctrans._gen_block` prefixes every statement with a `/*@L<line>*/` marker; `cli._render_c_error` parses tcc's `file:line:column` errors, walks back to the nearest marker and maps it to an Impor line, printing `C 编译错误: 第N行 列M` + the source line + a caret + a hint (keeping the raw message when mapping fails).
- **⑨ Recursion limit ≥ 3000**: `Interpreter.__init__` sets `sys.setrecursionlimit(200000)`; `_call_closure` explicitly throws `RecursionDeep` at 3200 levels, preventing the tree-walking interpreter from smashing the C stack into a whole-process segfault. The fast backend and tree walker share the same 3200-level limit, so whether a script uses classes no longer changes the limit. `wrap_py_error` maps native `RecursionError` to `RecursionDeep` ("recursion too deep: beyond the interpreter stack limit (about 3200 levels)").
- **⑩ Repository hygiene**: added `LICENSE` (MIT), `CHANGELOG.md`, `.gitignore`; cleaned leftover artifacts from the root (`imporc_args.txt`, `imporc_self_raw.exe`, `out2.c` and this round's probe scripts), keeping the two historical tools `_setstack.py` / `_diag2.py`.
- **imporc synced**: the self-hosting compiler followed the `rt_index` / `div` / `type` / `set array[index]` fixes and was rebuilt to 184832 bytes (8 MB stack), with the A→B→C→D self-hosting loop byte-identical.
- **Path-with-spaces fix**: `imporc_args.txt` split arguments on spaces, so in a directory such as `D:\...\Impor(I++) 3.3.0\` the script path was truncated and `fileread: 无法打开文件` appeared (making all three-end comparisons BUILD_FAIL). imporc now supports double-quoted arguments and the runner writes `build "path" -o "path"`; reruns in the desktop mirror directory are 20/20 green.
- **New regressions** `tests/test_v41.py` (13 items): Unicode character semantics, three semantic alignment cases, 1000-level recursion and limit diagnostics, memory-semantics wording, tcc error reverse lookup (real tcc compiling illegal C verifies the `第3行` mapping), C backend overflow errors and Unicode alignment.

### v3.2.0 (automatic memory management + advanced editor ✅)
- **Interpreter memory management**: new `MemoryManager` in `impor/memory.py` — allocation counting, cumulative byte estimates, peaks, live objects by type, automatic collection at a threshold (20000 objects by default), manual `collect()`, cleanup of objects from failed module loads; `impor/interpreter.py` is wired throughout (arrays/dicts/instances/closures/modules and other allocation points).
- **Four memory builtins (available on three ends)**: `mem()` prints and returns the current memory summary; `memstats()` returns a structured dict (alloc/peak/live/collections/threshold/auto); `gc()` collects immediately and returns the collection count; `autogc(N)` sets the auto-collection threshold (0 disables). Callable from the interpreter, the C backend (`ctrans`) and the self-hosting compiler (`imporc`).
- **C runtime memory management**: `impor/c_runtime.c` gained global allocation counts/cumulative bytes/peaks, a managed-array registry (`rt_arr_reg` / `rt_arr_unreg`, auto-unregistering on free) and a string-literal intern pool (`rt_intern` + `v_str_lit`, allocating each literal once); `mem()` / `gc()` in standalone exes print "allocations N / cumulative B bytes / peak / managed arrays / interned constants" too.
- **New `impor mem` subcommand**: with no arguments it shows process memory (RSS + Python gc generation counts), live categories, the default threshold, the builtin list and usage; `impor mem script.impor` runs the script first, then prints "live before → live after / allocations this run / peak / collection count" plus the full memory report.
- **The editor rebuilt as Code Studio (`impor/editor.py` rewritten wholesale)**: dark theme (19-color token table, primary blue `#7aa2f7` + orange `#ff9e64` + green `#9ece6a`, avoiding large purple/indigo areas); Windows 11 DWM dark title bar + rounded corners + custom border/text colors, high-DPI aware, preferring Cascadia Code / JetBrains Mono / Fira Code.
- **Advanced interface**: hand-drawn rounded buttons (ghost/primary/success/danger), an explorer tree on the left (one-click expand of examples/docs/bootstrap/std/tests), a multi-tab notebook (dirty markers, close confirmation), a four-panel bottom area (output/problems/variables/memory), a status bar (version, file name, Ln/Col, encoding, live memory and allocations), a command palette (`Ctrl+Shift+P`, 26 commands including 10 samples) and a find bar (`Ctrl+F` highlighting all hits).
- **Editing experience**: token-level multi-color highlighting (keywords/flow words/builtins/strings (including triple-quoted)/numbers/comments (italic)/function names/class names/declarators/operators), current-line highlight, bracket matching, line-number gutter, auto-indent (+4 spaces after `:` or block statements), `Tab`/`Shift+Tab` block indent, `Ctrl+D` duplicate line, `Ctrl+/` toggle comment, `Ctrl+G` goto line, font zoom.
- **Run and build**: background-thread runs by default (UI never freezes, output batched through a queue every 80 ms), with debug mode on the main thread plus a stepping panel (call stack/locals/step in/over/out/continue); the Build button calls `impor build` in the background to produce a standalone exe; "Compile to Python" transpiles in one click.
- New regression tests `tests/test_v40.py` (13 items): MemoryManager counting/threshold/collector/switch, the four interpreter builtins, module cleanup hooks, C backend `mem/gc` in a standalone exe, `impor mem` with and without a script, editor static features and widget smoke tests when Tk is available.
- Editor UI self-test (a standalone script, 14 items) all pass: tabs, line numbers, multi-color highlighting, bracket matching, find highlighting, auto-indent, memory panel, the 26 palette commands and filtering, background run output, memory builtins, no purple theme.

### v3.1.0 (three ends unified ✅)
- **Syntax capability alignment across three ends**: the main interpreter / C backend (`impor/ctrans.py`) / self-hosting compiler (`bootstrap/imporc.impor` → `impor/imporc.exe`) align on classes, array iteration and control flow, producing line-identical output for the same workload.
- **imporc syntax completed** (`bootstrap/imporc.impor`, 1302 lines): `match/switch` (with `case/default` and `else` branches), `try/catch/finally` (both `catch Type` and `catch Type, var`, exception-type dispatch, `finally` always running, rethrow via `rt_throw_again` when uncaught), `repeat N`, array `for-in`, array literals `[..]` (→ `rt_arr_of`) and `range(N)` expressions (→ `rt_range`); `gen_block2` consumes both `{}` and indented block syntax.
- **C backend class support**: CGen gained class method generation (`static Val fnN(Obj *self, Val *args)`), method tables / field initializers / class registration via `reg_class`; `new X(...)` → `rt_new`, `obj.method(...)` → `obj_call`, `super().method(...)` → `rt_supercall`, `obj.attr` and `obj.attr = v` → `rt_objget` / `rt_objset`, and `self` inside methods → `lself`.
- **C backend array for-in**: `for x in arr` opened up from "only `range(...)`" to general array iteration (`rt_arr_get` element by element), matching the interpreter and self-hosting compiler.
- **8 MB stack patch (critical fix)**: `rc=3221225725` (0xC00000FD STACK_OVERFLOW) came from tcc-generated PE files defaulting to `SizeOfStackReserve = 1MB`, crashing on large-file compilation with the crash point drifting as code grew. A PE header stack expansion was added (`_setstack.py` as a standalone tool plus inline `patch_stack_exe` in `bootstrap/selfhost_check.py`); at 8 MB compilation is stable with no side effects.
- **Three-end consistency audit**: the same workload compiled and run through the main interpreter / `impor build` (C backend) / `imporc`, compared line by line — class inheritance with super and array for-in are **fully consistent across three ends**; the `match/try/repeat` workload matches between the main interpreter and imporc (the C backend does not support match/try/exception yet, deferred to v3.2).
- **Self-hosting loop re-verified**: A→B→C→D byte-identical (B artifact 76006 bytes, 52 functions; compared body 74660 bytes); the 8 MB stack patch is part of the loop, and `impor/imporc.exe` was upgraded to an 8 MB-stack self-hosted build.
- New regression tests `tests/test_v39.py` (9 items): interpreter class/array for-in/match/try, C backend class/array for-in, imporc match/try/repeat/each, and line-identical output for the same workload across three ends.

### v2.19.0 (complete self-hosted standalone compiler ✅)
- **Complete self-hosted standalone compiler**: `imporc` (a compiler written in Impor itself, `bootstrap/imporc.impor`) was upgraded to a full language compiler — supporting `class` definitions, inheritance, `new` construction, `super()` calls, `self/this`, attribute-chain reads and writes (`.name` / `.method()`), attribute assignment, `//` line comments, and automatic stripping of the `important` header line; `imporc.exe` is a **standalone executable** compiled from native C, with neither compilation nor execution depending on Python.
- **Class-oriented first**: the object runtime (`impor/c_runtime.c`, shared with the C backend) supports inheritance-chain method lookup, `__init__` constructors, field initializers, `super()` along the inheritance chain and object attribute reads/writes; `examples/oop.impor` (animal/dog/cat inheritance) produces precisely matching output after compilation by `imporc`.
- **imporc CLI**: `imporc.cmd run|build script.impor [-o out.exe]` and `imporc version`; `imporc run oop.impor` compiles and runs in one command, while `imporc build` produces a standalone exe.
- **Self-hosting loop re-verified**: the A→B→C→D generations are byte-identical (artifact 65776 bytes, 50 functions), and the compiler is now implemented in its own language; the old v2.14 bootstrapper is backed up as `bootstrap/imporc_seed_v214.exe`.
- Regression: **349 of 352 items pass**, with only 3 tkinter sandbox-environment failures as expected (matching the v2.18 baseline).

### v2.18.0 (visible new features: 2 items)
- **Brace blocks fully usable (indentation optional)**: `{` on the same line as a statement, `{` on its own line, and top-level `{...}` program blocks all parse; `if x > 0 { print(x) }` single-line blocks, nested blocks and C backend compilation are all supported — indentation and braces can be freely mixed.
- **Historical keyword scale (recorded in v2.18)**: at the time there were 58 English and 62 Chinese reserved words; Chinese keywords were all removed in v5.2, and 3.8.1 keeps only English reserved words. English additions were `fn` (function-definition alias, soft keyword), `let / local` (variable declaration), `elif` (elseif alias), `repeat` (count loop, soft keyword), `each` (for alias), `with / until / async / await / do / of` (reserved), `case / default` (match branches), `nil / null / none` (null literals), `static / readonly` (const aliases), `yield` (reserved) and `this` (current-object alias); the Chinese entries are historical records only and no longer participate in keyword recognition.
- Null literals throughout the chain: `none / nil / null` and the Chinese `空 / 无` all produce the NULL value (`v_null()`) in the interpreter and C backend, printing as None.
- `this` can replace `self` inside class methods: `this.x`, `this.method()` and brace-style class syntax work together.
- Conflict fixes: the three conflicts between new keywords and std / example identifiers were all resolved — `fn` and `repeat` became **soft keywords** (specially parsed only in statement position, still usable as function names, parameter names and builtin calls), and the Chinese "生成" was remapped to `产出` to avoid colliding with the 2048 example's function name.
- Full regression: **342 of 345 items pass**, with only 3 tkinter sandbox failures as expected (matching the v2.17 baseline); the self-hosting B/C/D generations are byte-identical.

### v2.17.0 (visible new features: 8 items)
- **C backend array support (the foundation for large standalone game exes)**: list literals `[1, 2, 3]`, subscript reads and writes `a[1]` / `a[0] = 9`, `len()` on arrays; 12 array builtins synced across all ends — `arrfill(size, value)` (size first), `arrappend` (returns the same array in place), `arrpop` (None when empty), `arrfind` (index or -1), `arrdup` / `arrrev` (new arrays), `shuffle` (in place), `max_arr` / `min_arr` / `sum_arr` aggregations, `list()` (0 arguments for an empty array, a numeric argument for a fixed-length zero array); interpreter and C backend exe output are line-identical.
- **Game example `examples/game_2048.impor`**: a pure-computation 2048 auto-demo (16-cell one-dimensional array, random 24-step strategy, board rendering, score accumulation); `python Impor.py build examples\game_2048.impor` produces a **standalone exe** (native C, no Python dependency at runtime).
- **Two C backend scope bugs fixed**: `var` declarations in top-level while/if bodies were not collected (`g4 undeclared`); `set name = ...` inside a function was wrongly treated as local instead of updating the nearest binding (`set 得分` had no effect). Both now match the interpreter's v2.10 scope semantics.
- New keyword **`const`** (read-only constant): assigning or compound-assigning after `const 速度 = 100` reports "cannot modify"; duplicate declarations error.
- New keyword **`switch`** (an alias of `match`): `switch x { case 1: ... default: ... }`, with the Chinese keyword `开关`.
- Relaxed syntax: **numeric underscores** `1_000_000` / `10_000_000_000` / `3.141_592` (supported by both the lexer and the C compiler ccomp).
- Performance: **bench re-measured at 4.1× speedup** (v2.16 baseline was 3.2×) — string concatenation in rt_add switched to a single malloc+memcpy, and array support added a large batch of native C builtins.
- New regression tests tests/test_v36.py (13 items): interpreter/C backend array consistency, const read-only/duplicate declaration, the switch alias, numeric underscores, and a 2048 smoke test (interpreter + built exe).

### v2.16.0 (visible new features: 6 items)
- New `div(a, b)` integer-division builtin (flooring, matching Python's `//`; division by zero errors): synced across the interpreter's builtins, the C backend ctrans, the shared runtime rt_idiv and the pure-C compiler ccomp, with the interpreter and standalone exe producing identical output (`div(7,2)=3, div(-7,2)=-4, div(7,-2)=-4, div(-7,-2)=3`).
- The REPL gained a builtin help system: `?` / `help` shows the help menu; `help()` lists all 59+ builtins with Chinese descriptions (a new `BUILTIN_DOCS` cheat sheet in builtins.py); `help(print)` / `help("print")` shows a single entry; help commands are not recorded in history.
- New `impor env` environment diagnostics command: prints platform / Python version / source root / C compiler imporc.exe / tcc / self-hosting seed and artifact B / REPL history / package cache paths.
- New `impor demo` one-click examples command: with no arguments it lists the built-in example directory (hello/cn/grade/fib/guess/snake); `impor demo name` runs one directly.
- New `impor bench` performance command: runs the same arithmetic loop script through the interpreter and a native C backend exe, printing elapsed time and speedup (about 3× measured on a 1M-iteration loop).
- `impor version` enhanced: shows platform / Python / C backend availability / self-hosting state (imporc.exe, imporc_self.exe).
- New regression tests tests/test_v35.py (12 items): div semantics (including negatives and division by zero), REPL help injection, and env/demo/bench/version smoke tests.

### v2.15.0 (self-hosting loop achieved ✅)
- The self-hosting seed bootstrap/imporc.impor was extended: indentation tokens (IND/DED with multi-level pending indentation), full translation of func/if/elif/else/while/return/expression statements, function pre-registration and forward declarations, segmented output for function/global/main sections, rt_truth/rt_cmp wrappers, and l_/g_ variable routing.
- Three self-hosting kernel bugs fixed: a trailing empty slice in top_ind() derailing the indentation stack; a NULL buffer for zero-argument function calls inside expressions; wrong escape-sequence output in esc_str (\n/\\/\") corrupting string newline semantics.
- Self-hosting loop verified: imporc.exe compiles the seed → B; B compiles the seed → C; C compiles the seed → D; the B/C/D generations are byte-identical (39868 characters / 40450 bytes, 46 C functions).
- New bootstrap/selfhost_check.py one-command loop verifier (A→B→C→D four-step comparison).

### v2.14.0 (self-hosting seed + kernel fixes)
- New self-hosting seed bootstrap/imporc.impor: a small compiler written in Impor (lexical scan + recursive-descent expressions + translation of top-level var/set/print statements, with the artifact calling tcc to produce a standalone exe); both running the seed in the interpreter (Step0) and compiling the seed with imporc.exe (Step1) pass.
- New self-hosting tool builtins fileread/filewrite/system/exit, registered across the interpreter, C backend and C runtime.
- Two lexer kernel bugs fixed: string escapes `\"`/`\'` truncating early; string interpolation `{`…`}` pairing across string literals.
- Two memory crashes in the C compiler imporc fixed: memcpy/write overruns when the temporary buffer is NULL for zero-argument function calls (any in-expression call crashed, e.g. `"a" + f()`).
- C runtime rt_exit added; the shared runtime extracted into impor/c_runtime.c (ctrans.py reads it first, with an embedded copy as fallback).
- Added impor/ccomp.c (a pure C compiler) and impor/imporc.exe: translating an Impor subset with top-level functions/control flow/27 builtins, plus an IMPORC_TRACE debug hook.

### v2.13.0 (C backend: leaving the Python host)
- New C backend impor/ctrans.py: Impor AST → C source, with an embedded Val value-model runtime (numbers/strings/booleans/null, type preservation, lazy and/or, positive modulo, float `.0` formatting).
- New impor build FILE.impor [-o OUT.exe] command: tcc ships with the package and produces a standalone executable in one step, running without Python.
- Three C backend bugs fixed: FStr interpolation segments aligned by `.exprs` (previously using source text by mistake); cmd_build missing io/subprocess imports; boolean output aligned to True/False.
- The interpreter gained abs/min/max builtins, matching the C backend (clamp unified as all-float).
- New regression tests tests/test_v34.py (9 items): C backend exe output character-identical to the interpreter, friendly errors for unsupported features, build command registration.

### v2.12.1 (bug-fix release)
- Fixed: `impor run xxx.impor --smoke` no longer hangs (input/inputstr return automatically in smoke mode, so interactive examples exit instantly).
- Fixed: the transpiler's `import pkg.sub` matches the interpreter, binding the top-level package name (std_demo transpiled output now runs).
- Fixed: `impor test` scans both tests/ and examples/ by default and hints when no tests are found.
- Fixed: the REPL supports multi-line input with Chinese block-header keywords (函数/如果/当/类/尝试 …) and accepts exit()/quit().
- Fixed: the transpiler loads `from . import x` pure relative imports as submodules, matching interpreter behavior.
- New regression tests tests/test_v33.py (10 items; 300 tests passing overall).

---

**Chinese original**: [`README.md`](README.md) — this English edition is a full translation of the main body; changelog entries are kept complete (one bullet per original item), while the detailed Chinese phrasing of historical patches lives in the Chinese edition.

