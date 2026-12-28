# Review: Faust's `GUI.h` and related headers

Reviewed 2026-12-27 against Faust 2.95.5, whose `faust/gui/GUI.h` was identical to
[`master-dev`](https://github.com/grame-cncm/faust/blob/master-dev/architecture/faust/gui/GUI.h).
These are suggestions; nothing here is implemented yet.

**Summary:** don't use the `GUI` class. Some of the headers it includes are useful for control
metadata and slider scaling.

## Why not `GUI`

- **Data races:** `modifyZone` writes Faust's control values (zones) directly from the calling
  thread. We write atomics that the audio thread copies before each block; see the
  [parameters ADR](adr/2026-12-27-parameters.md).
- **Live swaps:** its widgets are tied to zone pointers, which change on recompile. Our parameters
  are matched by path, so set values survive swaps.
- **Little to gain:** syncing is polling. `updateAllGuis()` compares zones with cached values and
  calls `reflectZone()` on changes. It also relies on global static state.

## Useful parts

| Piece | Use |
|---|---|
| `MetaDataUI.h` | Shows how to interpret `[unit:Hz]`, `[scale:log]`, `[style:knob]`, menus, tooltips and hidden controls |
| `ValueConverter.h` | Linear, log and exp mapping between slider position and value |
| Bargraph callbacks (`UI.h`) | Meters and other readouts from the DSP |
| `uiTimedItem` (`GUI.h`) | The idea of queuing timestamped changes |

`native/cljn_faust/params.hpp` currently ignores both `declare(...)` metadata and bargraphs.

## Suggested order

1. **Metadata:** store the `declare` key/value pairs on each `param` and expose them as a Clojure
   map. This is simpler than inheriting from `MetaDataUI` and works for any UI (the window, CLAP).
2. **Log/exp sliders:** convert in the UI, using `ValueConverter.h` or the same formulas in Clojure.
   `ctl!` keeps taking real values such as Hz.
3. **Meters:** after each block, the audio thread copies bargraph zones to atomics, which the UI
   polls. Slow polling misses short peaks unless they are held.
4. **Timed events, later:** these allow tighter timing and button presses shorter than a block, but
   need a queue and blocks split at event times. Write our own: `GUI.h` uses a global map of ring
   buffers keyed by zone pointer.

Steps 1 and 2 are small and don't touch the audio thread.

## Licence

`GUI.h`, `MetaDataUI.h` and `ValueConverter.h` are LGPL 2.1 or later. An exception allows
distributing a larger work under other terms if the Faust section is unmodified, so include the
headers as they are rather than copying and editing them.
