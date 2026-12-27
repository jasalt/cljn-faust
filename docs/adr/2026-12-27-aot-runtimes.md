# ADR: Support both AOT runtimes, with libfaust as the runtime compiler

- Date: 2026-12-27
- Status: Accepted for x86_64 Linux
- Beads: cljn-faust-s8o.4, cljn-faust-292.5

## Evidence

| | `--runtime dynamic` | `--runtime static` |
|---|---|---|
| Test | `cljn-faust.native-test` | `spikes/aot_static.jank` |
| libfaust LLVM and interpreter backends | pass | pass |
| ClojureNative `eval` | pass | unsupported by design |
| Direct `cpp/box*` calls | not in this test | pass |
| Binary size | 86 MB, plus libLLVM and libclang-cpp | 8.4 MB, plus libfaust (172 MB) |

Both were built with `-O2` and run under `en_US.UTF-8`. The binaries found `libfaust.so`
without `LD_LIBRARY_PATH`, through Nix store paths.

Later the same day the whole test suite was built with `-O2` and run in both runtimes
(`AOT=dynamic|static ./run-tests`), one program per test file:

| | dynamic | static |
|---|---|---|
| Tests | all 14 pass | 13 pass; `native-test` needs `eval` |
| Program size | 86 to 91 MB | 9.5 to 13 MB, without the window |
| Build time | 9 to 48 s | 10 to 44 s, without the window |
| First window with two synths (JIT: 5.5 to 5.8 s) | 0.22 s | 0.12 s |

The null-driver tests had no xruns. No library code had to change. Three test files did:
two used a native function without including its header, and one defined its own `run!`
(see [gotchas](../gotchas.md)).

## Decision

- Library code must not need `eval` or runtime `cpp/raw`. Then a static binary can still
  build and compile new Faust graphs while running.
- Programs that need a REPL use the dynamic runtime.

## Consequences

- Graph lowering must be ordinary compiled functions, not generated code.
- The binaries still depend on the Nix store. Packaging for other machines is untested.
- libfaust also needs its library files at runtime when importing library functions.
