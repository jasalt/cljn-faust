# Spikes

Throwaway probes behind the ADRs in `docs/adr/`. Not project code.

- `coexistence.jank`: stock libfaust (static LLVM 21) inside ClojureNative (LLVM 23).
- `angles.jank`: direct interop, LLVM, interpreter and C++ source backends on one synth.
  `fy::classic` sets the C++ locale; remove the call in `-main` to reproduce the crash.

They were run on 2026-12-27 with a hand-extracted Faust 2.95.5 in `/tmp/fx/faust`
(the Faust library path is hardcoded in `angles.jank`):

```sh
/nix/store/316awfhngyqjk4l8w29xpwl0dzz5pc7f-jank-git/bin/jank \
  -I /tmp/fx/faust/include -L /tmp/fx/faust/lib -l faust \
  --module-path spikes run-main angles
```
