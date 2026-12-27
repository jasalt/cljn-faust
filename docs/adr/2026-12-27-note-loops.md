# The audio thread plays loops of notes

Status: accepted, 2026-12-27

## Context

Notes could only be sent by hand, and take effect at the next block. Playing a rhythm from Clojure
would depend on thread wake-ups, garbage collection and compiles that block the REPL.

## Decision

- `(loop! synth beats notes)` gives a synth one repeating loop, as data. `steps` writes common
  rhythms briefly. Clojure functions build variations; there is no pattern language.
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

## Consequences

- Many notes at different times mean many short blocks, which cost more. Not measured.
- A loop replaced from the REPL changes at once, not at the next bar.
- Exported programs and plugins have no loops; a plugin's host sends the notes.

Not tested: listening, real sound hardware, long sessions, tempos that aren't whole frames per beat
(rounding is under one frame by construction).
