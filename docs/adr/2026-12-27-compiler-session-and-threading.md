# ADR: One serialized compiler session, no libfaust calls on the audio thread

- Date: 2026-12-27
- Status: Accepted. Points 1 to 4 are implemented
- Beads: cljn-faust-s8o.1

## Context

From Faust master (2.98.4) source:

- `createLibContext()` replaces the global `gGlobal` without freeing the old one. Box and
  Signal handles belong to that context. Constructors take no lock.
- Factory creation, instance creation and instance deletion all take the same API lock. The
  lock is held for a whole compile, so instance operations can block that long.
- `deleteDSPFactory` frees the machine code.
- `createSourceFromBoxes` can return an error message as if it were source code.

## Decision

1. One owner thread or lock covers context creation, graph building, compilation and
   context destruction.
2. Clojure code describes graphs as immutable data. Native Box handles exist only while
   that data is lowered inside a session, and never reach user code.
3. The audio thread only calls `compute` and swaps pointers. It never creates, deletes or
   compiles.
4. A replaced processor is retired through a queue and freed on the control thread:
   instance first, then factory. `../jank-synth/native/jank_synth/engine.hpp` has a working
   design to reuse.
5. The source generator wrapper validates the graph first and never treats returned text as
   proof of success.

## Implementation

`native/cljn_faust/compiler.hpp` and `src/cljn_faust/session.jank`:

- `with-session` holds a lock for the life of one libfaust context and releases it if the body
  throws. Nested sessions are an error.
- Boxes are integer handles carrying their session's number. Using one outside its session throws
  instead of reading freed memory.
- Processors are integer ids. The registry shares ownership, so freeing an id while another
  thread renders is safe. The instance is destroyed before its factory.

`session-test` covers failures inside a session, stale handles, double free, and 8 threads
compiling at once with failing imports mixed in. It passes in the JIT and in a dynamic AOT build.
A small static AOT program using the same code also passes.

Points 3 and 4 are implemented by the [audio engine](2026-12-27-engine-hot-swap.md). Point 5 is
still open and belongs to C++ export.
