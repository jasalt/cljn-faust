# ADR: Graph data model

- Date: 2026-12-27
- Status: Accepted
- Beads: cljn-faust-s8o.5, cljn-faust-s8o.6, cljn-faust-s8o.7, cljn-faust-s8o.8

## Decision

A graph is `{:inputs [:x] :outputs [expr ...]}`. Expressions are numbers, names, or vectors such
as `[:* :x 0.5]`, `[:delay :x 3]`, `[:feedback :y body]` and `[:faust "fi.lowpass(2)" a b]`. The
full list is in `src/cljn_faust/graph.jank`.

- Graphs are checked before anything native runs. Errors carry the path to the bad expression.
- There are no seq, par, split, merge or route operators: names and nesting express the wiring.
  `[:faust ...]` accepts any Faust expression.
- The cache key is the data itself, not printed text, because ClojureNative prints `:/` as `:`.
  `1` and `1.0` give different keys, since Faust treats them differently.
- Equal expressions in the same scope share one Box, and are checked only once.

## Evidence

`graph-test` runs every operator through the LLVM and interpreter backends, compares the two, and
checks the values against known results, except `:<=`, where only agreement is checked. It also
covers nested feedback, shadowing and ten kinds of invalid graph. An expression nested 18 deep
with 2^18 paths compiled in about 150 ms.

Library import cost, one run in the VM: about 50 ms for the first import in a process, then 0.4 to
12 ms per expression. Boxes can't outlive a session, so imports are cached within one session only;
a warm three-import synth lowers in about 19 ms and compiles in about 40 ms in total.

## Consequences

- Hashing isn't cached by ClojureNative vectors, so its cost follows the number of paths, not of
  distinct expressions: 10 ms at 2^18 paths. Deeper sharing will need explicit names.
- Faust drops trailing inputs that no output uses, so a processor can have fewer inputs than its
  graph. The engine must use the processor's count.
- `[:faust ...]` arity is only known when compiling, so that error comes later than the others.
- `[:out k [:faust ...]]` picks one output of a multi-output expression, such as a stereo reverb.
  Using several outputs of equal expressions runs it only once; `graph-test` checks this by timing.
