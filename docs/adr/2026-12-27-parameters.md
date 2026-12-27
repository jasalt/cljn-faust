# ADR: Parameters are atomics copied before each block

- Date: 2026-12-27
- Status: Accepted
- Beads: cljn-faust-p3b.2

## Decision

- Each playing voice lists its own sliders, number entries, buttons and checkboxes
  (`native/cljn_faust/params.hpp`). `ctl!` writes an atomic; the audio thread copies it to Faust's
  control zone before each block. Faust's `MapUI` writes zones directly, which would be a data race.
- `ctl!` addresses the newest sound by label or by path, such as `"env/attack"`. Unknown and
  ambiguous names are errors, and so are values that aren't finite numbers; then nothing changes.
  Values are clamped to the slider's range. One call checks and writes everything under the control
  lock, so a swap can't come in between. The audio thread may still hear the values of one call in
  two different blocks.
- On a swap, values the user has set carry over to parameters with the same path. Untouched ones
  take the new defaults, so editing a default in code is heard.

## Evidence

`params-test` covers each rule above and checks that `ctl!` doesn't change the compile count. On the
null driver, 2000 changes during 10 swaps gave no xruns.

## Consequences

- Changes take effect at block boundaries and aren't smoothed. Use `[:faust "si.smoo" ...]` in the
  graph where steps would click.
- Setting a button to 1 and back to 0 within one block can be missed.
- A parameter that disappears for one swap loses its set value.
- Bargraphs (meters) are ignored for now.
