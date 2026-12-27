# Restart sounds on a swap, with a short crossfade

Status: accepted, 2026-12-27; lining up added the same day after a listening test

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

## Lining up (cljn-faust-p3b.7)

On a real sound card, with 0 xruns, the user heard knocks in step 4 of `cljn-faust.listen`, which
recompiles a filtered saw 100 times. In the engine, 40 swaps of a similar sound at different places
in its period dipped by up to 8.8 dB for about 20 ms, and a sine by up to 12.5 dB: old and new are
out of phase and partly cancel. There were no jumps or level peaks.

So the first 2304 frames (48 ms at 48 kHz) of a new version are now rendered in advance on the
control thread. When the swap starts, the audio thread finds the place in them that looks most like
the last 1024 frames heard, and starts there. If nothing is alike (correlation under 0.5), it starts
at the beginning. The same 40 swaps then dip by less than 0.05 dB for both sounds. `swap-test`
covers this; the engine before it dropped 7.9 and 11.5 dB in that test. The user listened again on
the same sound card and found step 4 clean.

- The search takes 0.16 ms (median) on the audio thread in the JIT, 0.012 ms with `-O2`. Only one
  slot per block does it; others wait for the next block.
- `ctl!` during those first 48 ms is heard only after them. Before, it took one block.
- Not lined up: sounds played by notes, sounds with inputs, and a first `play!`.
- Sounds repeating slower than about 37.5 times a second, or not at all (noise, chords, rhythms),
  may still dip.

### A faster search (cljn-faust-1bk, cljn-faust-gk8)

The search recalculated five sums at every offset. Now those of the new version alone are prepared
on the control thread for the coarse search, those of the heard sound are calculated once, and the
rest is added four samples at a time. `./dev rt-kernels baseline`, 10,000 searches, in ms
([data](../benchmarks/2026-12-27-line-up.edn)):

| | Before, median / p99.9 | After, median / p99.9 |
|---|---|---|
| JIT | 0.313 / 1.421 | 0.160 / 0.852 |
| JIT `-O2` | 0.058 / 0.541 | 0.012 / 0.037 |

The old search could also choose a wrong place. If the coarse search preferred the very first or
last offset, the exact match could be on the side it can't look at. A saw with a 64-frame period
was up to 2 frames off; one with a 16-frame period could be rejected. Now the best place between
the ends is always examined, and an end as well if it seems better. That costs up to 10 more
full-length comparisons in the worst case.

Compared with the old search on 9,702 synthetic cases (7 kinds of sound, 9 periods), 389 chose
another offset. The correlation was then at most 0.000003 lower, and up to 0.35 higher. 10 cases
that used to be rejected are now lined up, and none the other way round. The user
heard no problems in `cljn-faust.listen` on the Fedora host, which recompiles a filtered saw 100 times.

## Consequences

- Editing a sound with a long echo or reverb makes its tail drop out and build up again. Keeping
  effects in a separate synth avoids that; see [effect-routes](2026-12-27-effect-routes.md).
- Slow cycles start over on every edit.
- Warm-up runs with silent input, so it doesn't fill an effect fed by `route!`. Control calls from
  other threads wait while it renders.

Not tested: lining up at other sample rates, sounds played by notes, large edits.
