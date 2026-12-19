# Host positioning: who Impor is for

Status: **decided 2026-12-14**. This file is the source of truth for positioning.
Every README claim, benchmark, and roadmap item must be traceable to this page.

## One sentence

**Impor serves internal tooling inside large software organizations, and deliveries where the source code must not leave the building.**

Not "a better Python". Not "a language for everyone". A narrow, defensible host.

## Why this host

This is the only layer where all four incumbent languages are structurally wrong at once:

| Situation | Why the incumbent fails | What Impor must provide |
| --- | --- | --- |
| A locked-down Windows machine: no Python, no Node, no package manager, no network | Python needs an interpreter and dependencies; Go/Rust need an SDK; C needs a build environment | one `.exe`, zero runtime, zero installer |
| A one-off internal tool, copied in, run once, deleted | Python pollutes the machine; Java/Node drag a runtime; general-purpose binaries are large | small single file, deterministic startup |
| Code delivered to a customer or another company, logic must stay confidential | Python ships source; `.pyc` is reversible; JS ships source; C/Rust binaries still carry symbols and strings | no plaintext source in the artifact, no debug symbols, a documented `--sealed` mode |
| A build step that must finish in milliseconds and be auditable | Rust compiles slowly; Go is fast but the toolchain is opaque; Python has no compiler | fast builds, a compiler small enough to read, reproducible output hash |
| A platform team supporting many product teams | ecosystems, libraries, hiring | **do not compete** — say so publicly |

## Requirements, each with an acceptance test

- **R1 Sealed delivery.** `impor build --sealed x.impor -o x.exe` leaves no `.impsrc`, no `.impor`, no debug text. Test: `strings`/byte scan on the artifact finds zero source lines; directory contains exactly one file.
- **R2 Zero runtime.** The artifact runs on a clean Windows VM with no Python, no VC++ redistributable beyond documented system DLLs. Test: fresh VM, double-click.
- **R3 Deterministic startup.** Cold start measured p50/p95 by a script on a named reference machine, published next to the number. Test: `tools/bench_startup.ps1`.
- **R4 Reproducible build.** Same source + same compiler + same flags → same SHA-256. Any non-determinism is documented, not hidden.
- **R5 English diagnostics.** Position + why + fix + doc anchor, in English by default, stable error codes (`E1xxx`).
- **R6 Auditability.** No network access during build (`--offline`), a dependency list a security team can read in an afternoon, compiler size stated in lines.
- **R7 Signing.** Instructions for Authenticode signing with a corporate certificate; published SHA-256 for every release.
- **R8 No surprises.** No telemetry, no hidden writes outside the output path, file access is explicit.

## Current gaps (measured, not guessed)

| Priority | Gap | Evidence |
| --- | --- | --- |
| **P0** | Every `build` writes `<output>.impsrc` containing the **full plaintext source** next to the binary | `out2.c:20884` (`rt_filewrite(... ".impsrc", g_raw ...)`); `launcher/impor_cli.impor:162` |
| **P0** | No `--sealed` mode; nothing strips the sidecar or debug text from a delivery | `impor build` has no such flag |
| **P1** | Hundreds of `_*.exe`, `*.bak`, experiment files sit in the package root; a security reviewer cannot tell what ships | package root listing, 2026-12-14 |
| **P1** | CLI and error output are Chinese-first | `docs/en-first-baseline.json` (`cli` area: 18,237 CJK chars) |
| **P1** | No threat-model document; native code is not encryption and must not be sold as one | missing |
| **P2** | No signing or reproducibility document | missing |

## What we may and may not claim

May claim: single file, no runtime, no installer, millisecond builds, small auditable compiler, source not shipped in sealed mode.

May **not** claim: "unbreakable", "encrypted source", "faster than Rust", "Python replacement", "enterprise-grade security". A native binary can be reverse-engineered; say it plainly in the threat model. Honesty is the product here.

## Copy for the first screen

> Impor is for internal tools that must run where Python cannot be installed, and for code that must not ship as source.
> If you need libraries, use Python. Kernel work, use C. High-concurrency services, use Go. Zero-cost abstractions with memory safety, use Rust.

## 90-day plan

1. **Sealed build (P0).** Add `--sealed`: suppress `.impsrc`, strip paths and debug strings, print the artifact SHA-256. Acceptance: R1 test passes; one file in the output directory.
2. **Clean delivery tree (P1).** Move every experiment, `.bak` and `_*.exe` out of the package root into `_lab/`; ship a `dist/` that contains only what a customer receives.
3. **English CLI (P1).** `impor --help`, `impor version`, the top 20 error codes, and the `new` template in English; Chinese behind `--lang zh`.
