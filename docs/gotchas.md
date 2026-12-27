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

## Dividing by zero can kill the process

Seen in ClojureNative `5e6b01ef1`: `(/ @n @n)` with `n` holding `0.0` dies with SIGSEGV, and
`(/ 1 0)` with SIGFPE, both inside a `try`. `(/ 1.0 0.0)` with literals gives `Infinity`. **Do:**
check divisors in control code, and write `##NaN` or `##Inf` when you need them. Division inside a
graph (`[:/ a b]`) runs in Faust and isn't affected.

## Faust names the root UI group after the program

A box imported with `DSPToBoxes` keeps the name given there as its root group, not the name of the
final processor. Both use `cfaust::root_name`, so that it can be left out of parameter paths.

## `flush` isn't implemented

In ClojureNative `5e6b01ef1`, `(flush)` throws "TODO: port flesh". **Do:** leave it out, and run
under `stdbuf -oL` when piped output must appear at once.
