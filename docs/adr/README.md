# Architecture decision records

| ADR | Status | Decision |
|---|---|---|
| [stock-libfaust-in-process](2026-12-27-stock-libfaust-in-process.md) | Accepted | Load nixpkgs libfaust next to ClojureNative's LLVM |
| [classic-locale-for-libfaust](2026-12-27-classic-locale-for-libfaust.md) | Accepted | libfaust runs under the classic C++ locale |
| [backend-roles](2026-12-27-backend-roles.md) | Accepted | LLVM live, interpreter as oracle, C++ for export |
| [compiler-session-and-threading](2026-12-27-compiler-session-and-threading.md) | Proposed | Serialized compiler, no libfaust on the audio thread |

Name new records `<date>-<slug>.md`. Record evidence and what was not tested. Open work is
tracked in beads (`bd ready`), not here.
