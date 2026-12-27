# ADR: LLVM factory as the live backend

- Date: 2026-12-27
- Status: Accepted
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

## Update: why `cpp/raw` rendered slower

ClojureNative's JIT compiles at `-O0` unless told otherwise. Same synth, one uncontended run
of two compiles per level (`JANK_FLAGS=-O1 ./dev angles`):

| JIT level | Compile, incl. parse | Render 10 s |
|---|---|---|
| default (`-O0`) | 207-210 ms | 82-85 ms |
| `-O1` | 302-307 ms | 37 ms |
| `-O2` | 349-360 ms | 39 ms |
| LLVM factory, for reference | 179-204 ms | 30-33 ms |

`-O3` and `-march=native` gave no further gain. The remaining 20% or so is unexplained. The
flag also applies to all other JIT code in the process.

The roles above stand: at equal render speed the LLVM factory still compiles faster, and its
code can be freed. If the C++ route is ever used live, run with `-O1`. Faust's own flags such
as `-vec` were not tested.
