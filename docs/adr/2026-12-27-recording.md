# Record the output through a ring and a writer thread

Status: accepted, 2026-12-27

## Decision

- `(record! path)` and `(stop-recording!)` write the final mix, after gain and clipping, as a stereo
  WAV file of 32-bit floats. No library is needed, and no rounding is added.
- The audio thread copies into a ring of 2.7 s (at 48 kHz) and never waits. A C++ thread writes it
  to disk every 20 ms.
- If the ring is full, whole pieces are left out. `stop-recording!` reports them as
  `:dropped-frames`; a failed write, such as a full disk, is an error there.
- The header is rewritten about once a second, meant to keep the file readable after a crash.
- WAV sizes are 32 bits, so a file ends at 4 GB, about 2.9 hours at 48 kHz. Later output counts as
  dropped.

## Evidence

`record-test`: 3 s on the null driver of a signal that counts frames had no gap, and the number of
frames matched the engine's blocks, with no xruns. Rendering 2,000,000 frames as fast as possible
overran the ring; frames written and dropped added up to the total. Writing to `/dev/full` gave the
error.

## Consequences

- An existing file is replaced without asking.
- One recording at a time, of the whole mix, not of single synths.

Not tested: a crash during recording, the 4 GB limit, long recordings, slow disks, real sound
hardware.
