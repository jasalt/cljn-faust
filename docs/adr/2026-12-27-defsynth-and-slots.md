# ADR: Synths are named, and play in fixed mixer slots

- Date: 2026-12-27
- Status: Accepted
- Beads: cljn-faust-hdg.1

## Decision

- The engine mixes 16 slots. Each has its own current, fading and pending voice, so synths start,
  stop and swap independently.
- `defsynth` defines a value `{:name :graph}`. The name, including its namespace, identifies the
  sound. Evaluating a changed definition swaps it if that name is playing; an unchanged one does
  nothing.
- A bad definition throws before anything is swapped, so the old sound goes on.
- Parameters become sliders. A bare start value gets a very wide range; `[start lowest highest]`
  sets one.
- `play!` on a playing synth restarts it, with `ctl!` values kept.

This differs from the sketch in `ideation.md`, where `play!` returns a handle: with names, live
editing needs no handle, but one synth can't play twice at once. That is left to polyphony
(cljn-faust-hdg.4).

## Evidence

`synth-test` checks each rule, and redefines a synth 10 times while it plays on the null driver: no
xruns or bad samples. The largest sample-to-sample step in an offline swap stayed within that of the
fade itself. The same steps were run by hand in the terminal REPL, including a bad edit.

## Consequences

- Compiling happens in the REPL thread, which blocks for that long. Audio doesn't.
- The mix isn't scaled down for several synths; it clips at -1..1. Use `amp` or `set-gain!`.
- Control calls are safe together, but `play!` and `stop!` from two threads at once may pick the
  same slot.
