# ADR: One serialized compiler session, no libfaust calls on the audio thread

- Date: 2026-12-27
- Status: Proposed (from source reading; not yet implemented)

## Context

From Faust master (2.98.4) source:

- `createLibContext()` replaces the global `gGlobal` without freeing the old one. Box and
  Signal handles belong to that context. Constructors take no lock.
- Factory creation, instance creation and instance deletion all take the same API lock. The
  lock is held for a whole compile, so instance operations can block that long.
- `deleteDSPFactory` frees the machine code.
- `createSourceFromBoxes` can return an error message as if it were source code.

## Proposed decision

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

## To validate

Concurrent compile requests, exceptions during lowering, and swap under load.
