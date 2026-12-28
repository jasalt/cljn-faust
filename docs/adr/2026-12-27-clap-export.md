# Export synths as CLAP plugins

Status: accepted, 2026-12-27

## Context

An exported plugin should sound like the live synth, including its notes. `../jank-synth` has a
CLAP wrapper (MIT, same author), but its voice handling and parameters belong to that engine.

## Decision

- `write-plugin!` writes one C++17 file. It needs only the CLAP headers (MIT) to build. The dev
  shell provides them as `CLAP_PREFIX`.
- The live engine's parameters, note handling and buffers moved to `instrument.hpp`. The exporter
  embeds the text of that file, so the engine and plugins run the same code. The CLAP side
  (`export/clap_main.cpp`) follows the structure of the `../jank-synth` wrapper.
- `:voices` makes an instrument with the same note labels and stealing rules as `play-poly!`.
  Without it, the sound always runs. It is an effect if it uses its inputs.
- Events split the block, so notes and parameters apply at their exact frame. The live engine still
  applies them at block boundaries.
- Parameter ids are hashes of the path, so they survive edits that keep the name. Saved state
  stores values by path. The plugin id comes from the synth's name unless `:id` is given.
- The exporter first builds the sound with the interpreter, so a missing `gate` is an error at
  export and no file is written.

Splitting blocks showed a fault in the shared code: the 64-frame fade of a stolen note was cut to
the block length, 10 frames in our case. It now continues over several blocks. The live engine had
the same fault with blocks under 64 frames.

## Evidence

`clap-test` builds six plugins with GCC 16.2 and runs them in a small host, `clap_host.cpp`.

| Plugin | Compared with | Largest difference |
|---|---|---|
| bass, 2 s | LLVM offline | 3.0e-7 |
| drums, 2 s | LLVM offline | 8.4e-5 |
| pad, 2 s | LLVM offline | 2.6e-4 |
| room, effect with constant input, 1 s | LLVM offline | 3.0e-8 |
| organ, two notes, 0.5 s | live engine, offline driver | 6.0e-8 |

It also checks exact event frames, MIDI notes, stealing, parameter limits and saved state.

clap-validator 0.4.1 reports no failures for any of the six; 9 to 12 of its 44 tests are skipped as
not applicable. On `room` it sometimes warns that denormal input is slow (3.0 times in one run, and
a warning in 2 of 8 repeats). The plugin sets flush-to-zero, and rendering 20 million frames took
0.21 to 0.24 s with either normal or denormal input, so we take it for timing noise.

`spikes/qtractor-host` runs two of them in Qtractor 1.6.4, a real host, on JACK's dummy driver at
48 kHz with 256-frame blocks. The probe instrument plays into the room effect, and the recorded
output is checked. Both load, notes start and end, and automation changes a parameter. A project
saved by Qtractor sounds the same when reopened. With its automation removed, the effect still gets
its value back from the plugin's saved state. Two full runs passed.

Seen in Qtractor, from a trace of the events it sends:

- Automation was heard 1345 to 2625 frames after its place. The plugin applies an event at the frame
  it is given; Qtractor sent these late, at the start of a block.
- A note at the very start of the project is cut off, because note-offs follow it in the same block.
- Values that a project has only in `<params>`, without plugin state, don't reach the plugin.

The plugins are 72 to 84 KB and need only the C and C++ runtime libraries.

## Consequences

- The licences of Faust library functions apply to exports. They are in the `declare` lines of the
  file; there is no `--info` as in programs.
- A plugin built in the dev shell needs a recent libstdc++ (`GLIBCXX_3.4.32`). Build it on the
  target system for older ones.
- More than 256 note events at one frame are dropped, without an error.
- No note expressions, pitch bend, sustain pedal, MIDI channels or tail reporting. A window is
  optional; see [shared-window](2026-12-28-shared-window.md).
- The validator isn't in our nixpkgs. The test uses `$CLAP_VALIDATOR`, `PATH` or the build in
  `../planet-synth`, and says so when it skips it.

Not tested: hosts other than Qtractor, a plugin host with a sound card, listening, other compilers, macOS, Windows, aarch64.
