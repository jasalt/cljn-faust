# Route synths into other synths

Status: accepted, 2026-12-27

## Context

An echo or reverb inside a synth runs once per note, and starts over whenever the synth is edited
(see [polyphony](2026-12-27-polyphony.md) and [state-across-swaps](2026-12-27-state-across-swaps.md)).
Both go away if the effect is a synth of its own.

## Decision

- `(route! synth effect)` sends a synth's stereo output into another playing synth instead of the
  main mix. The effect reads it as `:left` and `:right`. `(route! synth)` undoes it.
- Each synth has one destination. Several may share an effect, and effects can be chained.
- Loops are refused with an error. Feedback belongs inside a graph, with `:feedback`.
- The engine runs each slot after the slots that feed it, whatever their numbers, so a chain adds
  no delay.
- All 16 routes are one atomic word. The audio thread never sees half a change.
- A rerouted synth fades out on the old route in one block (at most 256 frames) and in on the new
  one in the next.
- Routes belong to slots, so they survive a redefinition. Stopping an effect sends its sources to
  the main mix, and a newly started synth is always unrouted.

## Evidence

`route-test` checks offline: sharing, chains in both slot orders, loops, stereo, and that rerouting
has no jump. A 3 s reverb fed by a polyphonic synth kept its tail when that synth was redefined.
On the null driver (VM, 256 frames at 48 kHz) 60 route changes with notes gave 0 xruns.

## Consequences

- A synth can't go to an effect and the main mix at once. Use the effect's own dry/wet mix.
- When an effect stops, its sources are suddenly heard without it.
- Editing the effect itself still restarts its tail.
- Exported programs of an effect render with silent input.

Not tested: real audio hardware, long chains of heavy effects.
