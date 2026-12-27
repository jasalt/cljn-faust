# ADR: Support both AOT runtimes, with libfaust as the runtime compiler

- Date: 2026-12-27
- Status: Accepted for x86_64 Linux
- Beads: cljn-faust-s8o.4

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

## Decision

- Library code must not need `eval` or runtime `cpp/raw`. Then a static binary can still
  build and compile new Faust graphs while running.
- Programs that need a REPL use the dynamic runtime.

## Consequences

- Graph lowering must be ordinary compiled functions, not generated code.
- The binaries still depend on the Nix store. Packaging for other machines is untested.
- libfaust also needs its library files at runtime when importing library functions.
