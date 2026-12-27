# ClojureNative + Faust: development and research plan

Goal: a live-programmable synthesis environment where Clojure code builds Faust Box/Signal
graphs directly, compiles them to native code in process, and swaps them into running audio.

Task status lives in beads (`bd ready`, `bd list`). Decisions live in [docs/adr](docs/adr/README.md).
This file holds the reasoning. Source: `ideation.md`, Faust 2.95.5 and master 2.98.4, and the
sibling projects.

## 1. Where things stand (2026-12-27)

The basic idea works. Spikes in `spikes/` ran inside a ClojureNative JIT process:

| Question | Result |
|---|---|
| Can libfaust's LLVM 21 live beside ClojureNative's LLVM 23? | Yes, with the stock nixpkgs package |
| Can Clojure call Box constructors directly? | Yes: `(cpp/boxMul (cpp/boxWire) (cpp/boxReal ...))` compiled and gave correct samples |
| Can the Faust standard library be used? | Yes, through `DSPToBoxes` |
| Do the LLVM, interpreter and C++ backends agree? | Yes, within 2.7e-7 over one second |
| Can both compile at the same time? | Yes: 849 Faust compiles during evals and forced GCs, no failures |
| Does it work in AOT binaries? | Yes, with the dynamic and static runtimes, including engine, exports and window; static has no `eval` |
| Can compiled code be freed? | Yes for LLVM factories; RSS levels off |
| Do invalid graphs fail cleanly? | Yes for one arity error; more cases needed |

One trap: ClojureNative's global C++ locale corrupts Faust's numbers and causes crashes. See the
[locale ADR](docs/adr/2026-12-27-classic-locale-for-libfaust.md).

Hot swap and polyphony work on the null driver. Not tested yet: real audio output and any platform
except x86_64 Linux.

## 2. Architecture

```text
Clojure functions and defsynth
        |  immutable graph data
        v
validate, normalise, hash  ------> cache hit: reuse factory
        |
        v
compiler session (serialized, classic locale)
  lower data to Boxes  +  imported Faust library boxes
        |
        +--> LLVM factory --> instance --> audio engine (compute only)
        +--> interpreter  --> test oracle, possible preview
        +--> C++ source   --> AOT and CLAP export
```

Principles:

- Graphs are data until lowering, so they can be printed, diffed, hashed, cached and tested.
  Native handles never outlive a session.
- Parameter changes write to a control zone. Only structural changes compile.
- The native C++ part stays small: session, processor ownership, audio engine.

## 3. Angles

### Building the graph

| Angle | For | Against | Position |
|---|---|---|---|
| G1. Direct `cpp/box*` calls | No glue; proven | 51 of 77 constructor names are overloaded; raw handles escape easily | Use inside the lowering layer |
| G2. Graph data lowered to Boxes | Safe, cacheable, testable | A layer to maintain | **Main path** |
| G3. Signal API | Shared inputs are explicit; suits `let`-style code | Recursion and multi-output need care | Not used as a front end: imported boxes can't take computed Signals |
| G4. `DSPToBoxes` import | The whole standard library | Parsing took 26-48 ms; arguments must be wired as inputs | **Use for library parts** |
| G5. Generated Faust text | Simple, easy to debug | String building; what this project wants to avoid | Debugging and comparison only |

The main semantic trap is that using `(wire)` twice in a Box graph means two inputs, not one
shared input. Graph data therefore uses named inputs, and lowering does the splitting. See the
[named inputs ADR](docs/adr/2026-12-27-boxes-with-named-inputs.md).

### Turning it into code

| Angle | Position |
|---|---|
| B1. LLVM factory | **Live default**: fastest rendering, code can be freed |
| B2. Interpreter | Test oracle; possible instant preview. About 17 times slower to render |
| B3. C++ source through `cpp/raw` | Works. Fallback and basis for export. The JIT's default `-O0` made it slow; with `-O1` it renders within about 25% of B1 |
| B4. Custom Faust on LLVM 23 | Not needed now. Reconsider for package size or if coexistence breaks |
| B5. Separate compiler process | Not needed now. Reconsider if compiler crashes or stalls become a problem |

## 4. Phases

Each phase ends with something that runs. Stop conditions say when to change course.

### Phase 0: Foundation

A flake that follows ClojureNative's nixpkgs, a test runner, and the spikes turned into regression
tests, including the locale case.
**Stop if** coexistence fails under concurrent compiles: go to B3, then B5.

### Phase 1: Compiler core

The compiler session and processor ownership in C++, the graph data model with validation, lowering
for a core set of operators, library import, and readable errors. The Signal API, `cpp/raw`
optimisation and AOT spikes run alongside, because their results can change the design.
**Done when** graph data compiles from the REPL, the LLVM and interpreter backends agree on a set of
graphs, and bad graphs give Clojure errors.

### Phase 2: Live audio

An engine with offline, null and PortAudio drivers, crossfaded swaps and deferred freeing, adapted
from `../jank-synth`. Then parameters and `ctl!`, and a factory cache.
**Done when** repeated recompiles during playback cause no xruns on the null driver, and a run on
real hardware confirms it. The VM can't prove audio-hardware behaviour.

### Phase 3: Live-coding language

`defsynth`, a small oscillator/filter/envelope library, state handling across swaps, polyphony and
MIDI-style notes, and examples.
Default swap behaviour: carry over parameters by path, crossfade audio, and restart internal DSP
state. Copying state between different compiled structs is unsafe in general, so preserving it is
research, not a promise.

### Phase 4: Export and tools

Standalone C++ export, CLAP plugin, and a UI built on `../cljn-qt`.
**Done when** an exported synth matches the live one offline and runs without ClojureNative, libfaust
or LLVM. Reached for programs and CLAP plugins in our test host; no real plugin host tried yet. The
UI works offscreen ([ADR](docs/adr/2026-12-27-live-ui.md)); nobody has used it on a desktop yet.

### Phase 5: Playing music

`ideation.md` asks for musical structures and an Overtone-like environment. Loops of notes as data,
timed by the audio thread ([ADR](docs/adr/2026-12-27-note-loops.md)), and recording to a file
([ADR](docs/adr/2026-12-27-recording.md)). Both work on the null driver.
MIDI input is left out until someone can test it with a keyboard.
**Done when** loops play in time, can be replaced while they sound, and a session can be kept as a
file.

### Real-time processing research

[Research plan](docs/real-time-processing.md) (`cljn-faust-wly`): can ClojureNative numerical
kernels run without the Clojure runtime on an unregistered audio thread? Start offline with
waveform correlation and stereo gain. Keep the C++ callback unless the evidence supports a
separate decision. A reproducible negative result is useful too.

## 5. Measurements to keep

Compile time (first, repeat, cached), edit-to-sound time, render time relative to real time, worst
block time, xruns, and memory per recompile. Always compare on the same graphs, and record machine,
versions and locale. `nix develop -c ./bench [recompiles]` measures all of these and writes a file
to `docs/benchmarks/`.

First run, 2026-12-27, in the VM, for three saws, a resonant low-pass and a stereo reverb: compile
196 ms (median), cached 0.2 ms, edit to start of crossfade 217 ms, rendering about 460 times faster
than real time. 1000 recompiles while playing gave no xruns, a worst block of 0.4 ms (budget
5.3 ms), and 0.4 MB of memory growth over the last 900.

## 6. Risks

| Risk | Response |
|---|---|
| Locale corruption returns through another path | Test under `en_US.UTF-8` with constants of 1000 or more |
| Changing the global locale affects a host or ClojureNative | Settle in the compiler-session task |
| Upgrades break LLVM coexistence | Coexistence test on every upgrade; B3 as fallback |
| Large graphs compile too slowly for live use | Cache, keep the old sound until ready, interpreter preview |
| libfaust lock blocks control operations during a compile | Never touch it from the audio thread; measure control delays |
| Clojure GC pauses reach the audio thread | Audio thread runs C++ only and isn't registered with the GC; verify under load |
| AOT binaries behave differently from the JIT | All tests also run compiled: `AOT=dynamic` or `static` with `./run-tests` |
| Disk space: `/home` has 2.1 GB free and Faust unpacks to 910 MB | Free space before the flake, or slim the package |
| Licensing | libfaust is LGPL 2.1 or later; architecture headers have an exception. Library functions carry their own licences: check before shipping exports |

## 7. Decisions still open

None at the moment. The last one was the CLAP plugin: it follows the structure of the `../jank-synth`
wrapper but shares its note code with our engine ([ADR](docs/adr/2026-12-27-clap-export.md)). New
questions go here and become ADRs when their tasks close.
