# Testing

Run from the checkout with Nix and Bash 5. No need to enter `nix develop` first.

```sh
./verify quick                         # session-test + graph-test (~7 s warm)
./verify quick graph-test              # or name one or more suites
./verify affected                       # uncommitted changes, including staged and untracked
./verify affected src/cljn_faust/ui.jank  # explicit paths instead of Git discovery
./verify full                           # all suites including the window (~3.5 min)
AOT=static ./verify quick session-test  # also AOT=dynamic; use full for the whole suite
```

**During edits**, use the smallest relevant suite. `affected` selects first-line checks, not all
transitive dependents. For example, `session.jank` and `compiler.hpp` select session and graph;
`lower.jank` selects graph; export changes select export and CLAP. A changed test selects itself.
See `verify` for the map. Unknown code paths or removed tests trigger `full`; docs and local REPL
files are ignored. No code changes selects `quick`. After committing, pass paths explicitly.

**Before a milestone**, run `full` and both AOT modes for compilation-sensitive changes. Static
skips `native-test` (needs `eval`). Tests don't require a screen or a sound card: `ui-test` and
`clap-test` get a virtual screen, drawn without a GPU. `SHOW=1` uses the real one. For physical
playback see `cljn-faust.listen`.

## Threads

`nix develop -c test/tsan/run [seconds]` runs the engine under ThreadSanitizer, outside the JIT. Use
it after changing how threads share data in `engine.hpp`, `instrument.hpp` or `recorder.hpp`. Six
threads swap sounds, send notes, change loops, parameters and routes, and record, while the null
driver plays and is restarted. It first checks that a deliberate race is reported.

On 2026-12-27, 20 s gave no reports. Weakening the memory order of the retire queue, the note
queue, the handover or the recorder ring made it fail each time. Not covered: libfaust and its
compiled code (plain C++ sounds stand in), ClojureNative and its garbage collector, PortAudio, and
changes of sample rate. Only what happens in a run is checked.

## Memory and failures

`nix develop -c test/asan/run`, after `clap-test` has written the plugins, runs native code under
AddressSanitizer, with leak detection, and UndefinedBehaviorSanitizer, outside the JIT. Use it after
changing anything in `native/`. It covers the engine (the thread test's program), exported plugins in
the test hosts, and the REPL's window. It first checks that a deliberate leak and overflow are found.

`test/asan/faults.cpp` and `test/cljn_faust/clap_faults.cpp` make each allocation fail in turn, while
sounds are handed over and in a plugin's callbacks, and let the window's engine throw. The second
also runs in `clap-test`, without sanitizers.

Not covered: libfaust and its compiled code, ClojureNative and its garbage collector, sound cards,
and leaks inside Mesa and libX11, which are ignored.

## Windows in Qtractor

`nix develop -c spikes/qtractor-gui`, about 40 s, after `clap-test` has built the plugins. It opens
two plugin windows in Qtractor on a virtual screen, drags their knobs, and checks the values that
Qtractor saves. Run it after changing `export/clap_gui.hpp` or `gui/`. Pictures go to
`target/qtractor-gui`.

## Sound card

`nix develop -c ./dev cljn-faust.listen [block size]`, about 40 s; turn the volume down first. It
prints the device, sample rate, latency, scheduling of the audio thread, and xruns.

Fedora host, 2026-12-27, default JIT, ALSA device `default`, 48 kHz, one run each:

| Block | xruns | Longest block / budget | Reported latency |
|---|---|---|---|
| 64 | 0 | 0.73 / 1.33 ms | 37.3 ms |
| 256 | 0 | 0.92 / 5.33 ms | 32.0 ms |

The audio thread had no real-time priority (`SCHED_OTHER`). Blocks of 64 frames didn't lower the
reported latency, so there is no reason to prefer them on this setup. The user heard no
problems. Not tested: 128 frames, `-O2`, and a heavier load.

## Runner

- `verify` caches Nix development profiles under `target/verify/`, keyed by architecture and
  `flake.nix`/`flake.lock` contents. First use may add ~14 s. Source
  edits don't need a new shell. `VERIFY_REFRESH=1` refreshes a profile. Removing `target/verify/`
  when idle releases the profiles' store references. Never commit them.
- Inside `nix develop`, `./run-tests [-j 2] [name-test ...]` bypasses profile setup. It defaults
  to serial. `verify` defaults to two workers; `TEST_JOBS=1` forces
  serial. Only six offline JIT suites can overlap, in pairs. AOT, exports, UI, live audio and new
  suites run alone. Don't run multiple verification commands concurrently in one checkout.
- Each suite uses a fresh process. Look for `time NAME Ns` (includes launch and AOT build) and
  `NAME passed`. Nonzero exit, timeout (`TEST_TIMEOUT`, default 300 s per suite) or missing pass
  marker fails the run. Rerun timing failures serially on an idle machine.

## Optional dedicated test REPL

`./verify repl` starts a terminal REPL with its own nREPL port in `target/test-repl/.nrepl-port`.
It doesn't connect to or replace the live REPL. Keep it open for repeated offline checks:

```clojure
(require '[cljn-faust.graph-test :as g])
(time (g/-main))
;; After editing graph.jank, reload changed namespaces, then the test (resets failures).
(require 'cljn-faust.graph :reload)
(require 'cljn-faust.graph-test :reload)
(time (g/-main))
```

Check for `graph-test passed`, not just `nil`. Restart after header, macro or compiler flag changes.
Don't reuse this process for the window, audio or tests with shared state. Its working directory is
`target/test-repl`, not the project root. Confirm results with `./verify` in fresh processes.
See [optimization.md](optimization.md) for measurements and limits.
