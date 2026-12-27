# The audio thread plays loops of notes

Status: accepted, 2026-12-27

## Context

Notes could only be sent by hand, and take effect at the next block. Playing a rhythm from Clojure
would depend on thread wake-ups, garbage collection and compiles that block the REPL.

## Decision

- `(loop! synth beats notes)` gives a synth one repeating loop, as data. `steps` writes common
  rhythms briefly. Clojure functions build variations; there is no pattern language.
- Before submitting a pattern, ClojureNative applies defaults, validates up to 4096 notes, sorts by
  start and pitch, and rejects duplicate starts for the same pitch. Pitch must be a whole number
  from 0 to 127; fractional pitches are no longer truncated. A rejected edit leaves the previous
  loop in place. C++ stores the pattern and guards clock, pitch and size bounds.
- The audio thread keeps a beat clock and starts notes itself. Render blocks are split where a
  looped note starts or ends, so notes are on time to the frame.
- Loops of n beats start at multiples of n on one clock, so synths stay together and a changed loop
  joins in where it would be.
- Loops are swapped like voices: handed over by pointer and freed on the control thread. Notes
  already sounding keep their length. Redefining a synth keeps its loop and restarts sounding notes.
- `stop!` ends the loop. `notes-off!` releases its notes but not the loop.
- For one block while a route changes there is no splitting, because that change fades over one
  block. A note can then be up to 256 frames (5 ms) late.
- Tempo changes apply at the next driver block.

Compared by reasoning only: a Clojure thread sending notes ahead with time stamps. It would allow
endless generated music, but needs that thread to stay ahead of every pause.

## Evidence

`loop-test`: at 3000 frames per beat, note starts and ends were at the expected frames for blocks
of 7, 64, 100, 256 and 1000 frames. 60 new loops and 60 redefinitions while playing gave no xruns
on the null driver, with a worst block of about 0.25 ms, and the clock followed real time.

After moving construction to ClojureNative, `loop-test` passed in JIT and both AOT modes with
out-of-order input, a rejected replacement, 4096 notes and an infinite input sequence (rejected).
This did not measure construction latency at the note limit or test real audio hardware.

`spikes/dense_loops.jank` measures two more things, offline in the VM:

- At 97 beats per minute (29690.7 frames per beat), all 970 notes in 10 minutes started less than
  one frame after their exact time.
- Share of one core used by small two-saw synths, each with 8 notes per beat at 120 beats per
  minute. "Spread" means that no two synths start notes together:

| Synths, block | No loops | Same times | Spread |
|---|---|---|---|
| 4, 256 frames | 0.7% | 2.0% | 2.0% |
| 16, 256 frames | 2.5% | 7.4% | 8.1% |
| 4, 64 frames | 2.1% | 3.5% | 3.5% |
| 16, 64 frames | 2.7% | 8.3% | 8.9% |

So splitting blocks for spread notes costs little; most of the difference to "no loops" is the
sounding notes. The worst block in three runs was 1.95 ms of 5.3 ms, and 0.92 ms of 1.33 ms at 64
frames.

The spike also found a bug, now fixed: a loop started together with its synth lost its first note,
because the loop ran before the new voice was in place.

## Consequences

- A loop replaced from the REPL changes at once, not at the next bar.
- Exported programs and plugins have no loops; a plugin's host sends the notes.

Not tested: listening, real sound hardware, sessions longer than 10 minutes, heavy synths.
