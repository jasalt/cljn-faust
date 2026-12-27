# ADR: Use stock nixpkgs libfaust in the ClojureNative process

- Date: 2026-12-27
- Status: Accepted for development on x86_64 Linux
- Beads: cljn-faust-45u

## Context

ClojureNative links `libLLVM.so.23.1` dynamically. libfaust brings its own LLVM.
`ideation.md` and `../jank-synth/PLAN.md` both treat this as a major risk, and the
expected fix was a custom Faust build against LLVM 23.

nixpkgs at ClojureNative's pin (`1e69be93`) has Faust 2.95.5, with LLVM 21.1.8 linked
statically. Faust links with `--exclude-libs,ALL`, so the archive's symbols are hidden.

## Evidence

- `libfaust.so` has no `libLLVM` dependency and no undefined LLVM symbols. It exports 8
  weak `llvm::AnalysisManager` destructor symbols.
- It uses the same glibc 2.44 and libstdc++ (gcc 16.2.0) as the current ClojureNative
  package.
- `spikes/coexistence.jank`: Box graphs compiled to LLVM factories, interleaved with
  ClojureNative `eval` and `cpp/raw`. Samples were correct, an ill-typed graph gave an
  error message, C++ exceptions still worked afterwards, and the process exited with 0.
- `spikes/angles.jank`: 400 further factory create/delete cycles without failure.

- `spikes/concurrent.jank`, three runs: a C++ thread compiled a library synth in a loop
  (849 compiles in total, three in four with LLVM) while the main thread did 300 evals and
  600 `cpp/raw`-related evals per run, allocated, and forced a GC every fifth round. No compile
  failed and no eval was wrong. A third thread rendered 256-frame blocks at 48 kHz pace: 0 of
  about 32,600 blocks finished late. The worst block took 2.8 ms of the 5.3 ms budget in one
  run and about 0.2 ms in the others. The cause of the 2.8 ms block is not known.

## Decision

Take `pkgs.faust` from ClojureNative's nixpkgs and load it in process. Don't build a custom
Faust, and don't move compilation to another process, unless new evidence calls for it.

## Consequences

- The package is large: 910 MB unpacked, of which `libfaust.so` is 172 MB. A slimmer
  derivation is an optimisation, not a prerequisite.
- The 8 exported weak symbols are a small remaining interposition risk. Recheck them on
  every Faust or ClojureNative upgrade; the coexistence spike should become a test.
- AOT binaries work too: see [aot-runtimes](2026-12-27-aot-runtimes.md).
- Not tested: aarch64, macOS, real audio hardware, and sessions longer than
  about a minute.
