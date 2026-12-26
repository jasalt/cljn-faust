# ADR: LLVM factory as the live backend

- Date: 2026-12-27
- Status: Accepted for the first vertical slice; revisit after the optimisation spike
- Beads: cljn-faust-lnu

## Evidence

Test synth: three sawtooths, a smoothed resonant low-pass and `dm.zita_light`, imported from
the Faust standard library with `DSPToBoxes`. Rendering is 10 s at 48 kHz in 256-frame
blocks, in the Lima VM. These are single runs, so treat them as rough.

| Backend | Compile, incl. parse | Render 10 s | Max difference in 1st second |
|---|---|---|---|
| LLVM factory | 172-199 ms | 30 ms | reference |
| Interpreter | 102-107 ms | 522-532 ms | 2.4e-7 |
| C++ source through `cpp/raw` | 185-194 ms | 81-84 ms | 2.7e-7 |

- Parsing the library source took 26-43 ms of each compile.
- A one-multiply Box graph took about 6-12 ms with LLVM and 1.2 ms with the interpreter.
- 400 LLVM factory create/delete cycles showed no RSS growth in the full run. One separate
  run grew 49 MB in its first 200 cycles and nothing in the next 200.
- `../jank-synth` measured about 49 KiB retained per `cpp/raw` recompile in JIT mode, since
  that code can't be unloaded.

## Decision

- **LLVM factory**: default for live use. It renders fastest and its code can be freed.
- **Interpreter**: test oracle, and a candidate for instant preview while LLVM compiles.
- **C++ source**: the export and AOT path, and the fallback if LLVM coexistence breaks.

## Open

Why `cpp/raw` code renders about 2.7 times slower than the LLVM factory is not known. JIT
optimisation flags are the first thing to check. If it closes the gap, the C++ route gets
more attractive, because it needs no second LLVM at runtime.
