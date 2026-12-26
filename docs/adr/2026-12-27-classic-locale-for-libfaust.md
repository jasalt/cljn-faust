# ADR: Run libfaust under the classic C++ locale

- Date: 2026-12-27
- Status: Accepted (the requirement); the mechanism is provisional
- Beads: cljn-faust-lnu

## Context

A realistic synth crashed inside ClojureNative (SIGSEGV in `malloc`, or a DSP reporting -1
inputs and outputs), while the same C++ ran correctly as a standalone program. Two LLVMs in
one process looked like the obvious cause. It wasn't.

ClojureNative sets the global C++ locale from the environment at startup
(`compiler+runtime/src/cpp/jank/c_api.cpp`, lines 1102-1117). It resets `LC_NUMERIC` for C
only, not for C++ streams. Faust formats numbers with C++ streams, so under `en_US.UTF-8` it
wrote `4,096` for 4096. The generated C++ shows this directly:
`for (int l9 = 0; l9 < 4,096; ...)`.

The LLVM backend's failure is consistent with the same corruption in its JSON description,
but that JSON was not inspected.

## Evidence

The same program, changing only the locale:

| Locale | Result |
|---|---|
| `en_US.UTF-8` (default here) | LLVM backend crashes; generated C++ doesn't compile |
| `LC_ALL=C` in the environment | all backends pass |
| `std::locale::global(std::locale::classic())` in process | all backends pass |

Small graphs pass either way, since they contain no number of 1000 or more. A trivial smoke
test therefore doesn't catch this.

## Decision

Every libfaust call that parses, compiles, generates source or creates an instance must run
under the classic C++ locale. The native helper enforces this; users don't have to set
`LC_ALL`.

Start by setting the classic locale once at library initialisation, as the spike did.

## Consequences

- The global locale is process-wide. Setting it could affect other code in the process,
  such as ClojureNative's own `std::locale` users or a host application. Setting and
  restoring it around each call would race with other threads. The compiler-session task
  must settle this.
- Keep a regression test with constants of 1000 or more, run under `en_US.UTF-8`.
- Worth reporting upstream: Faust could imbue its streams with the classic locale, and
  ClojureNative could keep the C++ numeric facet classic.
