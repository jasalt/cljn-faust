# Gotchas

ClojureNative and libfaust traps hit in this project. See also
`../jank-synth/docs/gotchas.md`.

## A `thread_local` with a destructor crashes the JIT process at exit

An `inline thread_local std::vector<float>` in `cpp/raw`, first used on the main thread, works
but the process then dies with SIGSEGV (3 of 3 runs, no libfaust involved). Used only on a
`future` thread it exits cleanly (3 of 3). A likely cause is that the destructor runs after the
JIT has released its code; this wasn't confirmed. **Do:** keep such state in ordinary objects.

A crash at exit also swallows piped output, so a test that passed can look as if it printed
nothing. Rerun with `stdbuf -oL` to see how far it got.

`../jank-time-tracker/docs/upstream-issues/2026-12-14-jank-inline-thread-local-jit` describes a
related JIT problem.

## C++ namespaces can clash with Clojure ones in AOT builds

`cljn-faust.session` becomes the C++ namespace `cljn_faust::session`. A C++ variable called
`session` in namespace `cljn_faust` then fails to compile in AOT builds, but works in the JIT.
**Do:** native code here uses the namespace `cfaust`.

## Two mistakes that only AOT builds notice

- Using a native function whose header only another namespace includes. The JIT accepts it; an AOT
  build fails with `use of undeclared identifier`. Name the header in the `ns` form of each namespace that uses it:
  `(:include "cljn_faust/engine.hpp")`. We keep C++ in headers this way; `cpp/raw` is left only in
  spikes that compile C++ at runtime with `eval`, and in one-file upstream examples.
- Defining a function named like one in `clojure.core`, such as `run!`. The JIT warns and replaces
  it; an AOT program builds, then stops at start with `run! already refers to ...`. A static program
  exits with status 0 even so. Use another name, or try `(:refer-clojure :exclude [run!])`, which
  we haven't tested.

`AOT=dynamic ./run-tests` finds both.

## The JIT compiles C++ at `-O0`

Pass `JANK_FLAGS=-O1 ./dev <ns>` before measuring code compiled through `cpp/raw`.

`./dev` keeps `-O0` for live work, because `-O2` makes evaluation slower. Use `JANK_FLAGS=-O2 ./dev`
for blocks of 64 frames or many sounds. Medians in the VM, null driver, 64 frames, 5 runs each
([data](benchmarks/2026-12-27-live-flags.edn), `spikes/live-flags`):

| | `-O0` | `-O1` | `-O2` |
|---|---|---|---|
| Start and stop, warm cache | 3.3 s | 4.7 s | 5.1 s |
| Define and call a small new function | 85 ms | 193 ms | 224 ms |
| Changed `defsynth` until its fade begins | 75 ms | 88 ms | 88 ms |
| Peak memory after 31 of each | 637 MB | 762 MB | 765 MB |
| Longest audio block (the budget is 1.33 ms) | 0.43 ms | 0.11 ms | 0.11 ms |

None of these 15 runs missed a deadline. With an empty compiler cache, starting took 7.6, 9.0 and
9.2 s (3 runs each, 256 frames). Each level has its own cache of about 70 MB. The last `-O` flag wins.

## Faust breaks under a digit-grouping locale

See [the locale ADR](adr/2026-12-27-classic-locale-for-libfaust.md).
It can also crash: `spikes/rt_worker.jank` aborted twice with `free(): invalid next size` while compiling
in the background, and not once `cfaust::use_classic_numbers` was called first.

## NaN from arithmetic, and integer division by zero, kill the process

Seen in ClojureNative `5e6b01ef1` on x86_64, even inside a `try`:

- A NaN made by a calculation dies with SIGSEGV when boxed: `(/ @n @n)` with `n` holding `0.0`,
  infinity minus infinity, or the square root of -1. `##NaN` itself is fine. **Do:** check
  `std::isnan` in C++ before returning a value that may be NaN.
- `(/ 1 0)` dies with SIGFPE. **Do:** check divisors in control code.

Division inside a graph (`[:/ a b]`) runs in Faust and isn't affected. Drafts for upstream are in
[upstream-issues](upstream-issues/README.md).

## Faust names the root UI group after the program

A box imported with `DSPToBoxes` keeps the name given there as its root group, not the name of the
final processor. Both use `cfaust::root_name`, so that it can be left out of parameter paths.

## `flush` isn't implemented

In ClojureNative `5e6b01ef1`, `(flush)` throws "TODO: port flesh". **Do:** leave it out, and run
under `stdbuf -oL` when piped output must appear at once.

## A missing C++ header may use up all memory

Seen once: with a wrong include path to a large GUI library, loading a namespace reported `file not
found`, then the process grew to 6 GB and the kernel killed it (exit 137). Two small reproductions
without that library just failed normally, so the cause is unknown. To be safe when
changing include paths, run under
`systemd-run --user --scope -p MemoryMax=4G -p MemorySwapMax=0 ...`.

## An uncaught C++ exception uses up all memory in the JIT

In ClojureNative `5e6b01ef1`, a `std::runtime_error` thrown by an included C++ function and not
caught grew the process to its 4 GB cap within 8 s (exit 137), without printing the message. The same
exception caught with `(catch cpp/std.exception e ...)` was fine. AOT not tested. **Do:** catch C++
exceptions in `-main` and print `(cpp/.what e)`; use the memory cap above.

## Stop native threads before the JIT frees the code they call

The window's thread calls inline functions from our headers, which the JIT compiled. If a program
ended with the window open, that thread crashed in freed code: 5 of 5 times. An `atexit` handler in
the window's library ran too late. A static object in a JIT-compiled header, whose destructor joins
the thread, runs early enough: 0 of 5 (`gui_closer` in `gui/engine_link.hpp`).

## Qtractor asks for a plugin's window through a host without extensions

Qtractor 1.6.4 calls `is_api_supported` on a temporary instance whose host has no timers. A plugin
that answers no there never gets an Edit button. **Do:** check for timers in `create` instead.

## No sound, and ALSA can't open `libasound_module_pcm_pipewire.so`

Nix's ALSA looks for plugins only in its own package, but the default device on Fedora and most
other desktops needs PipeWire's plugin. The dev shell sets `ALSA_PLUGIN_DIR` to the one from
nixpkgs; leave and re-enter a shell that was opened before that was added. Checked in the VM
against a PipeWire server with a virtual output: without the variable the device couldn't be
opened, with it the examples were recorded from that output. Confirmed on a Fedora
host with a sound card.

The other messages at start (`Unknown PCM cards.pcm.rear`, `unable to open slave`, `jack server is
not running`) come from PortAudio trying every device. Similar ones appeared in the VM when sound
worked.
