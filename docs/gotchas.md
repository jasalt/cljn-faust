# Gotchas

ClojureNative and libfaust traps hit in this project. See also
`../cljn-qt/docs/clojurenative-gotchas.md` and `../jank-synth/docs/gotchas.md`.

## A `thread_local` with a destructor crashes the JIT process at exit

An `inline thread_local std::vector<float>` in `cpp/raw`, first used on the main thread, works
but the process then dies with SIGSEGV (3 of 3 runs, no libfaust involved). Used only on a
`future` thread it exits cleanly (3 of 3). A likely cause is that the destructor runs after the
JIT has released its code; this wasn't confirmed. **Do:** keep such state in ordinary objects.

A crash at exit also swallows piped output, so a test that passed can look as if it printed
nothing. Rerun with `stdbuf -oL` to see how far it got.

`../jank-time-tracker/docs/upstream-issues/2026-12-14-jank-inline-thread-local-jit` describes a
related JIT problem.

## C++ namespaces can clash with Clojure ones in AOT builds

`cljn-faust.session` becomes the C++ namespace `cljn_faust::session`. A C++ variable called
`session` in namespace `cljn_faust` then fails to compile in AOT builds, but works in the JIT.
**Do:** native code here uses the namespace `cfaust`.

## The JIT compiles C++ at `-O0`

Pass `JANK_FLAGS=-O1 ./dev <ns>` before measuring code compiled through `cpp/raw`.

## Faust breaks under a digit-grouping locale

See [the locale ADR](adr/2026-12-27-classic-locale-for-libfaust.md).
