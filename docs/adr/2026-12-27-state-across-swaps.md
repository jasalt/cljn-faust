# Restart sounds on a swap, with a short crossfade

Status: accepted, 2026-12-27

## Context

A swap starts the new version from cleared state, so echoes, reverb tails and slow cycles start
over. Copying Faust's internal state is unsafe in general: two compiled programs can lay it out
differently. We compared restarting, longer crossfades, and running the new version silently for a
while before the swap (warm-up).

## Evidence

`spikes/swap_state.jank` edits a gain from 0.3 to 0.29 after about 3 s and compares the level, per
50 ms over 0.8 s, with a version that was never interrupted. Largest drop in dB:

| Sound | Restart, 20 ms fade | Restart, 100 ms | Restart, 500 ms | 1 s warm-up, 20 ms |
|---|---|---|---|---|
| Sine, 220 Hz | -1.3 | -4.8 | -19.7 | -1.3 |
| Saw through low-pass | -0.5 | -2.3 | -3.7 | -0.5 |
| Echo, 0.3 s | -10.6 | -10.6 | -7.4 | -2.5 |
| Reverb only, 4 s | -6.2 | -6.1 | -4.8 | -1.3 |

- Longer fades make steady tones worse: old and new are out of phase and cancel. The spike sets
  the phase difference to half a period for the sine, its worst case.
- A sound with a 0.2 Hz swell jumped by about 13 dB in every variant, because the swell restarts.
- Rendering 1 s of warm-up took about 7 to 11 ms for these small sounds, including copying the
  samples to Clojure. Warm-up of 0.2 s helped the echo and reverb little.

The fades are computed in the spike from offline renders, not by the engine.

## Decision

Keep the default: restart, carry over parameters the user has set, and fade for 20 ms.
`set-fade!` changes the fade. No state is copied.

Warm-up isn't a default: it helps only sounds with tails, and moves envelopes and slow cycles
ahead. It is an option: `(engine/set-warm-up! ms)`, up to 10 s, for all later swaps. The new version
is rendered on the control thread before it is handed over. Sounds played by notes are left out, and
so is a first `play!`.

`warm-up-test` runs this in the engine. For an echo (0.3 s, 0.8 feedback, not the spike's) the
largest drop went from -13.5 dB to -4.1 dB with 1 s of warm-up. 20 such swaps on the null driver
gave no xruns.

## Consequences

- Editing a sound with a long echo or reverb makes its tail drop out and build up again. Keeping
  effects in a separate synth avoids that; see [effect-routes](2026-12-27-effect-routes.md).
- Slow cycles start over on every edit.
- Warm-up runs with silent input, so it doesn't fill an effect fed by `route!`. Control calls from
  other threads wait while it renders.

Not tested: listening, sounds played by notes, large edits.
