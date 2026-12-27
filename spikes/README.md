# Spikes

Throwaway probes behind the ADRs in `docs/adr/`. Not project code.

- `coexistence.jank`: stock libfaust (static LLVM 21) inside ClojureNative (LLVM 23).
- `angles.jank`: direct interop, LLVM, interpreter and C++ source backends on one synth.
  `fy::classic` sets the C++ locale; remove the call in `-main` to reproduce the crash.
- `concurrent.jank`: libfaust compiles, ClojureNative evals, GC and a paced render thread at once.
- `aot_static.jank`: runtime Faust compiles in a static AOT binary.
- `signals.jank`: the same graphs through Boxes and Signals, and named inputs lowered to Boxes.
- `swap_state.jank`: level drops after a swap, for several fades and warm-ups.

```sh
nix develop -c ./dev angles
```
