# ADR: Hot swap by crossfading separate voices

- Date: 2026-12-27
- Status: Accepted; not yet run on a real sound card
- Beads: cljn-faust-p3b.1

## Decision

`native/cljn_faust/engine.hpp`, adapted from `../jank-synth`:

- `play!` makes a new instance on the control thread and hands it over through one atomic pointer.
  The audio thread crossfades to it and returns the old one through a queue.
- A swap that arrives during a crossfade waits for it to finish, and the newest one wins. jank-synth
  drops the oldest voice at once instead, which can click.
- A voice shares ownership of its processor, so callers can `free!` an id right after `play!`.
- DSP state starts fresh on every swap.
- Output is stereo. Mono goes to both sides. NaN and infinity become silence and are counted, and
  samples are clipped to -1..1. Denormals are flushed to zero.

## Evidence

`engine-test`, in the VM with 256-frame blocks at 48 kHz (5.3 ms budget):

| Run | Swaps | xruns | Worst block | Freed on audio thread |
|---|---|---|---|---|
| 5 s | 21 | 0 | 0.18 ms | 0 |
| 120 s | 481 | 0 | 0.20 ms | 0 |

Every swap included a fresh compile. The null driver counts an xrun when a block finishes after its
deadline. Offline tests check that fades have no jumps, and that no compiled code is left over.

## Consequences

- With a long fade, a new sound can wait up to one fade before it starts.
- Both voices run during a fade, so CPU use is briefly the sum of the two.
- Input channels are silent for now.

## Not tested

- Real audio hardware (cljn-faust-p3b.5). In the VM, PortAudio finds no device and `start-audio!`
  throws a normal error. ALSA also failed to load its PipeWire plugin from the Nix store, in the VM
  and on the host, so the dev shell now sets `ALSA_PLUGIN_DIR` (cljn-faust-p3b.6). With it,
  PortAudio played through a PipeWire server with a virtual output in the VM: `cljn-faust.listen`
  had 0 xruns over 105 swaps, counting only blocks that took too long to render.
- Heavy synths, other block sizes in real time, and aarch64.
