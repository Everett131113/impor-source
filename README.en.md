# Impor (I++) — a small language that ships standalone binaries

Impor is a programming language implemented from scratch: hand-written lexer, parser, bytecode VM,
garbage collector, hash tables, Unicode tables, FFI. No LLVM, no C++ compiler framework, no
interpreter borrowed from somewhere else.

The compiler is written in C and bootstraps itself. Programs compile to a **single self-contained
Windows `.exe`** — no Python, no Node, no JVM, no .NET, no DLLs to ship alongside. Small demo
programs come out at roughly 100–115 KB.

- Website (Chinese): https://everett.is-a.dev/
- English landing page: https://everett.is-a.dev/en/
- Run it in a browser, nothing to install: https://everett.is-a.dev/playground/live.html
- Builtin index (243 builtins + 56 methods, all executed before documenting): https://everett.is-a.dev/builtins.html
- Author / provenance page: https://everett.is-a.dev/authorship/

## The interesting part is not the syntax

The syntax is deliberately boring — indentation blocks, `def`, `if/elif`, classes, `try/catch`,
`with`, closures. Nothing to argue about. What is unusual is the packaging story:

| What you get | What it costs the user |
| --- | --- |
| `.exe` from a `.impor` source file | nothing installed |
| HTTP server + routing in the standard library (`netzero` / `webzero`) | no npm, no `node_modules`, no virtualenv |
| Browser execution of the same language (`playground/impor.js`) | no toolchain, no server |
| FFI to C via `ctypes`-style bindings | no build system to learn first |

So `hello.impor` compiles to a 100 KB executable that runs on a fresh Windows machine with nothing
installed. That is the whole pitch: **a language whose output assumes less about the machine than
the languages around it.**

## Try it in 30 seconds

1. Open https://everett.is-a.dev/playground/live.html and press Run.
2. Or on Windows, download the zip from [Releases](https://github.com/Everett131113/Impor/releases),
   unzip anywhere, and run:

```text
impor version
impor hello.impor
```

## What is actually implemented

- **Front end**: recursive descent, emits bytecode directly (no AST in the C core), 46 opcodes,
  indentation blocks, type annotations, `class`/`struct`/`enum`/`switch`/`match`,
  `try`/`catch`/`finally`, `with`, closures, comprehensions, sets, dicts with insertion order.
- **Runtime**: NaN-boxed 64-bit values, pooled allocator with 14 size classes, generational
  mark-sweep GC with a pointer-hash dirty set, arbitrary-precision integers (Knuth D division),
  Unicode 15.1.0 tables (210,360 codepoint records), full case folding and NFKC normalization.
- **Conformance**: 167/167 official test programs pass on the C core.
- **NameError quality**: unknown names get Levenshtein suggestions across the builtin table,
  aliases, and extension packages (`lengh` → `len`, `strjoint` → `strjoin`, `strcount`).
- **Ecosystem**: a package manager (`ImPI`) with 24 published packages, global install,
  version constraints, lockfile checks, `pkg publish / outdated / update / deprecate`.

## Honest limitations

This is a one-person project with no funding, and it shows in places:

- **It is slower than CPython on raw bytecode work** (around 8 µs per bytecode step in the
  pathological case tracked in issue #1) and string `+` concatenation is O(n²) (issue #2).
  Performance work is an open item, not a finished claim.
- Only Windows x64 has a packaged release; macOS/Linux build from source.
- Standard library breadth is nothing like Python's — 243 builtins is small.
- Documentation is mostly Chinese today; this file is the English entry point.
- No LSP-grade editor integration packaged yet (a VS Code extension exists in `vscode-impor/`).

## Repository layout

This repository holds the **C core** (`core/src/core`, `core/src/cli`). The Python-era
implementation and the full development tree live in
[impor-lang](https://github.com/Everett131113/impor-lang) and
[impor-source](https://github.com/Everett131113/impor-source).

## License

Apache-2.0. "Impor" and "I++" are reserved trademarks; forks must rename and use a different icon,
see [TRADEMARK.md](TRADEMARK.md).

Author: Everett131113 (sole author). Provenance evidence — signed commits, Software Heritage
archives, PyPI upload timestamps — is collected at https://everett.is-a.dev/authorship/ with a
verification command for every claim.
