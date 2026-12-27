# Own voice handling for notes

Status: accepted, 2026-12-27

## Context

Notes need several instances of one sound, and rules for starting, releasing and stealing them.
Faust ships `mydsp_poly` in `faust/dsp/poly-dsp.h`. We compared it with our engine by reading the
2.95.5 source; we did not run it.

| | `mydsp_poly` | Needed here |
|---|---|---|
| Notes from another thread | `keyOn` changes voice fields and zones directly, no queue | A queue read by the audio thread |
| Parameters | Found by path in maps, written to zones | Atomics copied before each block, carried across swaps |
| Note shorter than a block | `keyOff` clears the gate before it is computed, so it is not heard | Heard |
| Stolen note | Fades over half a block, so depends on block size | Fixed fade |
| End of a note | First released block below -90 dB | Must survive a short silent gap |

## Decision

- `play-poly!` makes a slot voice with 1 to 64 instances that share one compiled program.
- Parameters labelled `freq` (Hz), `note` (MIDI number), `gate` and `gain` are set per note, as in
  Faust, apart from `note`, which Faust calls `key`. `gate` and one of `freq` or `note` are
  required. All others are shared and set with `ctl!`.
- Note events go through a queue of 256. A full queue is an error, not a dropped note.
- A new note takes an idle instance, else the oldest released one, else the oldest held one.
  A stolen note fades over 64 frames, then the new one starts from cleared state.
- A release waits until its note has sounded for one block.
- A released note is freed after 0.1 s below -90 dB.
- Redefining a synth replays held notes, oldest first, into the new version. Envelopes restart.

## Evidence

`poly-test` checks allocation, stealing order, release, short notes, redefinition and errors
offline, and that a stolen note has no jump larger than its fade. On the null driver (VM, 256
frames at 48 kHz) 400 notes with up to 16 instances of a small sound gave 0 xruns; the worst block
took 0.48 ms of 5.3 ms.

## Consequences

- Notes start at block boundaries, so timing jitters by up to one block. Sample-accurate events
  would need split blocks, as [exported plugins](2026-12-27-clap-export.md) do.
- An echo or reverb inside the sound runs once per note, and a gap over 0.1 s between echoes ends
  the note early. Shared effects need a separate stage.
- No pitch bend, per-note pressure, MIDI input or MIDI channels.

Not tested: real audio hardware, large sounds with many notes, other block sizes in real time, the
interpreter backend.
