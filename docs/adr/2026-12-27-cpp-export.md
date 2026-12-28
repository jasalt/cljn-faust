# Export synths as one C++ file

Status: accepted, 2026-12-27

## Context

An exported synth must run without ClojureNative, libfaust or LLVM. Faust can print a graph as a
C++ class, but the class expects `dsp`, `UI` and `Meta` from Faust's headers. Also,
`createSourceFromBoxes` can return an error message as if it were source, leaving its error string
empty. We saw that for an ill-typed box.

## Decision

- `cljn-faust.export/write-program!` writes one C++17 file: our own small versions of those three
  classes, Faust's generated class, and a `main` that renders a float WAV at 48 kHz.
- For both programs and CLAP plugins, `export.jank` assembles the source from embedded templates
  after releasing the compiler session. C++ handles `#embed`, Faust code generation, trial instrument
  construction and checked file writes. The exported runtime remains standalone C++.
- The box type is checked before generating, and the result must contain the class. Otherwise it
  throws and writes no file.
- Parameters are given as `name=value`, with the same names and limits as `ctl!`.
- `--info` lists the parameters and the licences Faust records for the library code used. The code
  is a mix, for example LGPL with an exception and STK-4.3. Whoever shares an export must check them.
- The dev shell now includes a C++ compiler, used by the test.

## Evidence

`export-test` builds each program with GCC 16.2 at `-O2`, renders 2 s, and compares every sample
with the LLVM backend:

| Synth | Largest difference |
|---|---|
| bass | 3.0e-7 |
| drums | 8.4e-5 |
| pad, with reverb | 2.6e-4 |

The test allows 1e-3. We didn't look into why pad and drums differ more. `ldd` shows only the C and
C++ runtime libraries. The programs are 50 to 70 KB.

After moving assembly to ClojureNative, all four program sources and six plugin sources were
byte-identical to the previous JIT outputs in JIT, dynamic AOT and static AOT. Both export suites
passed in each mode. This comparison did not measure export speed or test a DAW.

## Headers for other programs (cljn-faust-jpf, 2026-12-28)

`write-dsp!` writes only the generated class, for a program with its own engine, such as
planet-synth. `write-dsp-support!` writes the small `dsp`, `UI` and `Meta` classes once, so that
several generated classes can be used together. Faust's own options set the class name, namespace,
base class and double precision.

Faust's include guard has only the class name. Two classes with one name in different namespaces
would then leave one out without an error, so we add the namespace to the guard.

`export-test` builds three such headers into one program from two source files, with GCC. Two are
compared with the LLVM backend; the third calls a member function of its base class.

## Language level (cljn-faust-7xr, 2026-12-28)

Our C++ is C++20, with two exceptions:

- **Exported code is C++17.** Others build it, with their own compiler and settings, and it needs
  nothing newer. The tests build it with `-std=c++17`.
- **`export.hpp` uses `#embed`**, which Clang offers as an extension before C++26. It puts the
  templates into the program, so that exports from an AOT build don't need the source tree. The JIT
  and both AOT modes compile this header with ClojureNative's own Clang; no exported file contains it.

## Consequences

- Exports don't play notes or live audio. The CLAP plugin (cljn-faust-292.2) needs its own shell
  around the same generated class, and note handling.

Not tested: other compilers, macOS, Windows, renders longer than 2 s.
