# Spikes

Throwaway probes behind the ADRs in `docs/adr/`. Not project code.

- `coexistence.jank`: stock libfaust (static LLVM 21) inside ClojureNative (LLVM 23).
- `angles.jank`: direct interop, LLVM, interpreter and C++ source backends on one synth.
  `fy::classic` sets the C++ locale; remove the call in `-main` to reproduce the crash.
- `concurrent.jank`: libfaust compiles, ClojureNative evals, GC and a paced render thread at once.
- `aot_static.jank`: runtime Faust compiles in a static AOT binary.
- `signals.jank`: the same graphs through Boxes and Signals, and named inputs lowered to Boxes.
- `swap_state.jank`: level drops after a swap, for several fades and warm-ups.
- `rt-null`, `rt_null.jank`: a ClojureNative kernel in a patched copy of the engine, on the null
  driver. It runs in a copy of the whole project at `48fdb17`, so later changes don't affect it.
- `live-flags`, `live_flags.jank`: startup, eval, memory and block times at `-O0`, `-O1` and `-O2`.
- `qtractor-host`, `qtractor_host.py`: exported CLAP plugins in Qtractor, without a screen or a sound
  card. Run `nix develop -c ./run-tests clap-test` first; it builds the plugins. Needs write access
  to `/dev/snd/seq` (kernel module `snd-seq`). Results are in the CLAP export ADR.
- `qtractor-gui`, `qtractor_gui.py`: the windows of exported plugins in Qtractor, on a virtual screen.
  It has a PipeWire of its own, and `fake_alsa_seq.c` stands in for the ALSA sequencer, so it needs
  no access to `/dev/snd`.

```sh
nix develop -c ./dev angles
```
