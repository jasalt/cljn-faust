# Keep the audio callback in C++

Status: accepted, 2026-12-27

## Decision

The audio callback and its numerical loops stay in C++. A kernel generated from Clojure forms works in
our tests, but brings no measured gain. The experiment stays in `spikes/`.

| Build | `defn` | Typed kernel from a macro |
|---|---|---|
| Default JIT | rejected | inconclusive: one callee not identified, about 1.3x C++ time |
| JIT `-O2` | rejected | works at 128 and 256 frames |
| Dynamic AOT `-O2` | rejected | works at 128 and 256 frames |
| Static AOT `-O2` | rejected | works at 128 and 256 frames |

"Works" means on the null driver, for `likeness` only. It is not approval for a sound card.

## Evidence

Details and commands are in [real-time-processing](../real-time-processing.md).

- A `defn` takes and returns runtime objects and, in the JIT, compiles on its first call. That was the
  first failed gate, so none was run on an audio thread.
- The typed kernel made no calls and no syscalls in five traced calls on a thread unknown to the GC.
- In a patched copy of the engine its output was identical to C++. At 128 and 256 frames neither
  version missed a deadline, including 10 minutes of the typed one at each size in the JIT.
- At 64 frames both versions missed deadlines, mostly because the VM woke the thread late.
- The gate of median and p99.9 within 10% of C++ was inconclusive: 21 of 90 pairs failed, but so did
  5 of 20 pairs of C++ against itself.

## Consequences

- The macro emits C++ text that Clang compiles, so it adds a small language to maintain and only
  changes how the source is written.
- Nothing to roll back: the production engine was not changed.

Not tested: real sound hardware, real-time priority, sanitizers, kernels other than `likeness`.
