# Architecture decision records

| ADR | Status | Decision |
|---|---|---|
| [stock-libfaust-in-process](2026-12-27-stock-libfaust-in-process.md) | Accepted | Load nixpkgs libfaust next to ClojureNative's LLVM |
| [classic-locale-for-libfaust](2026-12-27-classic-locale-for-libfaust.md) | Accepted | Compiler sessions switch C++ number formatting to classic |
| [backend-roles](2026-12-27-backend-roles.md) | Accepted | LLVM live, interpreter as oracle, C++ for export |
| [aot-runtimes](2026-12-27-aot-runtimes.md) | Accepted | No `eval` in library code, so static binaries can compile graphs |
| [boxes-with-named-inputs](2026-12-27-boxes-with-named-inputs.md) | Accepted | Graph data uses names and is lowered to Boxes, not Signals |
| [graph-data-model](2026-12-27-graph-data-model.md) | Accepted | Expression vectors, checked before compiling |
| [compiler-session-and-threading](2026-12-27-compiler-session-and-threading.md) | Accepted | Serialized compiler, no libfaust on the audio thread |
| [engine-hot-swap](2026-12-27-engine-hot-swap.md) | Accepted | Crossfade between separate voices; free on the control thread |
| [parameters](2026-12-27-parameters.md) | Accepted | `ctl!` writes atomics; set values carry across swaps by path |
| [compiled-code-cache](2026-12-27-compiled-code-cache.md) | Accepted | Keep 32 graphs; reference counts make eviction safe |
| [defsynth-and-slots](2026-12-27-defsynth-and-slots.md) | Accepted | Named synths in 16 mixer slots; redefining swaps |
| [polyphony](2026-12-27-polyphony.md) | Accepted | Own voice handling with a note queue, not `mydsp_poly` |
| [state-across-swaps](2026-12-27-state-across-swaps.md) | Accepted | Restart with a 20 ms fade; no state copying |
| [cpp-export](2026-12-27-cpp-export.md) | Accepted | One C++ file that renders a WAV; own small base classes |
| [effect-routes](2026-12-27-effect-routes.md) | Accepted | `route!` feeds synths into effect synths; no loops |
| [clap-export](2026-12-27-clap-export.md) | Accepted | `write-plugin!` writes a CLAP plugin that shares the engine's note code |
| [note-loops](2026-12-27-note-loops.md) | Accepted | One note loop per synth, timed by the audio thread |
| [recording](2026-12-27-recording.md) | Accepted | Output goes through a ring to a writer thread; drops are counted |
| [cpp-audio-callback](2026-12-27-cpp-audio-callback.md) | Accepted | The callback stays C++; a ClojureNative kernel works but gains nothing |
| [shared-window](2026-12-28-shared-window.md) | Accepted | One Dear ImGui and Pugl window for the REPL and exported plugins |

Name new records `<date>-<slug>.md`. Record evidence and what was not tested. Open work is
tracked in beads (`bd ready`), not here.
