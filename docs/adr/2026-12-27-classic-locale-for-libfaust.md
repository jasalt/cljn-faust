# ADR: Run libfaust with classic C++ number formatting

- Date: 2026-12-27
- Status: Accepted and implemented
- Beads: cljn-faust-lnu, cljn-faust-s8o.1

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

Every compiler session first replaces the numeric facets of the global C++ locale with the
classic ones (`use_classic_numbers` in `native/cljn_faust/locale.hpp`). It does nothing if that
is already so, and it isn't undone afterwards. Users don't have to set `LC_ALL`.

- Only number formatting changes. Other facets, including UTF-8 handling, stay.
- Restoring the old locale after each call was rejected: the locale is process-wide, so other
  threads would see it flip back and forth.

## Consequences

- C++ streams elsewhere in the process stop grouping digits. A host application that relies on
  that would notice.
- If other code sets a grouping locale while a session is running, that compile can still break.
- `native-test` covers this under `en_US.UTF-8`, and fails if the fix is removed.
- Worth reporting upstream (cljn-faust-458.4).
