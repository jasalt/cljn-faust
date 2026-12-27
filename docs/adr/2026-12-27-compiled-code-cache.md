# ADR: Cache compiled code by graph, share it by reference count

- Date: 2026-12-27
- Status: Accepted
- Beads: cljn-faust-p3b.3

## Decision

- Compiled code and running instances are separate native objects. Processors and playing voices
  hold a counted reference to the code; the last one to go frees it, on a control thread.
- `cljn-faust.cache/compile-graph` keeps the 32 most recently used graphs, keyed by graph data and
  backend. A hit makes a new instance with fresh state.
- Eviction drops only the cache's reference, so it can't free code that is in use.
- libfaust options and sample format are fixed (single precision), so they aren't in the key. They
  must be added if they become configurable.

## Evidence

`cache-test` checks the compile count on hits and misses, separate state, eviction order, eviction
of a playing sound, and 6 threads competing for 2 places. No code is left over at the end.
A filtered sawtooth took about 115 ms the first time in its process, including the first library
import, and under 0.1 ms from the cache (one run, in the VM).

## Consequences

- The cache doesn't notice edits to imported `.lib` files. Call `clear!` after changing one.
- The limit counts graphs, not bytes. Memory use of a full cache wasn't measured.
