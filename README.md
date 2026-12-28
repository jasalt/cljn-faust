# cljn-faust

Live-programmable synthesis in [ClojureNative](https://github.com/clojurenative/clojurenative) with
[Faust](https://faust.grame.fr). Sounds are Clojure data, compiled to machine code in process and
swapped into running audio.

Early work. Tested on x86_64 Linux, mostly in a VM without a sound card; the examples have also been
played on one Fedora desktop.

## Try it

Needs Nix, and a ClojureNative checkout with submodules in `../clojurenative`.

```sh
nix develop -c ./dev
```

```clojure
(require '[cljn-faust.synth :refer [defsynth play! ctl! stop! start-audio! stop-audio!]])

(start-audio!)          ; or (start-audio! :null) without a sound card

(defsynth bass [freq 55 cutoff [800 50 8000] amp [0.3 0 1]]
  [:* amp [:faust "fi.lowpass(2)" cutoff [:faust "os.sawtooth" freq]]])

(play! bass)
(ctl! bass :cutoff 2000)
(stop! bass)
```

Evaluate a changed `defsynth` while it plays to hear the new version. If the new one has a mistake,
you get an error and the old sound goes on.

For notes, give the sound a `gate`, and a `freq` or `note`:

```clojure
(require '[cljn-faust.synth :refer [play-poly! note-on! note-off!]] '[cljn-faust.sounds :as x])

(defsynth keys [freq 440 gate [0 0 1] gain [0 0 1]]
  [:* 0.3 gain (x/adsr 0.01 0.2 0.5 0.3 gate) (x/triangle freq)])

(play-poly! keys 8)     ; up to 8 notes at once
(note-on! keys 60)
(note-off! keys 60)
```

Loops repeat notes in time, and can be replaced while they play:

```clojure
(require '[cljn-faust.synth :refer [loop! steps set-tempo!]])

(set-tempo! 100)
(loop! keys 4 (steps 4 [48 nil #{60 64 67} [62 64]]))  ; 4 beats: note, rest, chord, two halves
(loop! keys 4 [[0 48 2] [2.5 60 0.5 0.3]])             ; or [start pitch length gain]
(loop! keys)                                           ; ends it
```

An effect can be a synth of its own, shared by others. Its echoes go on while you edit them:

```clojure
(require '[cljn-faust.synth :refer [route!]])

(defsynth room [mix [0.3 0 1]] (x/reverb 3 mix [:left :right]))

(play! room)
(route! keys room)
```

`src/cljn_faust/sounds.jank` has ready-made oscillators, filters, envelopes and effects, and
`examples/example_synths.jank` three synths built from them (`./dev example-synths` plays them).
`examples/xmas.jank` is a longer session to evaluate form by form: bells, a choir and carols, changed
while they play (`./dev xmas` just plays it).
`src/cljn_faust/graph.jank` lists the expressions underneath. `[:faust "..." args]` reaches the
whole [Faust standard library](https://faustlibraries.grame.fr).

To keep what you play, as a stereo WAV file:

```clojure
(require '[cljn-faust.synth :refer [record! stop-recording!]])
(record! "take1.wav")
(stop-recording!)       ; {:path "take1.wav" :frames ... :seconds ... :dropped-frames 0}
```

To keep a sound as a program that needs neither ClojureNative nor Faust:

```clojure
(require '[cljn-faust.export :refer [write-program! write-plugin!]])
(write-program! bass "bass.cpp")
```

Then `c++ -O2 -std=c++17 bass.cpp -o bass && ./bass out.wav 5 cutoff=2000`. `./bass --info` lists
parameters and the licences of the Faust library code in it.

`write-plugin!` makes a CLAP plugin instead. With `:voices` it plays notes, as `play-poly!` does:

```clojure
(write-plugin! keys "keys.cpp" {:voices 8})
```

```sh
c++ -O2 -std=c++17 -shared -fPIC -fvisibility=hidden -I $CLAP_PREFIX/include keys.cpp -o keys.clap
```

`:gui? true` gives the plugin a window with a knob or switch per parameter, on Linux with X11 or
XWayland. Building it also needs Pugl and Dear ImGui, which the dev shell has:

```sh
scripts/build-gui
c++ -O2 -std=c++17 -shared -fPIC -fvisibility=hidden -I $CLAP_PREFIX/include keys.cpp $(scripts/build-gui --flags) -o keys.clap
```

To use a sound inside another C++ program, write only its class, and once the header it needs:

```clojure
(require '[cljn-faust.export :refer [write-dsp! write-dsp-support!]])
(write-dsp-support! "cljn_faust_dsp.hpp")
(write-dsp! bass "bass.hpp" {:class "bass" :namespace "my_app"})
```

`:double?` calculates in double precision; `:base` and `:include` set another base class.

For a window with knobs, a scope and the last error, call `(cljn-faust.ui/open!)` in the REPL after
requiring the namespace, or try it with the example synths:

```sh
nix develop -c ./dev live-window
```

It needs X11 or XWayland. The window follows `play!`, `ctl!`, `stop!` and changed `defsynth`s.

## Working on it

- `./verify affected` checks local edits; `./verify quick` runs session and graph tests. See [Testing](docs/testing.md) for full checks, timings and the test REPL.

- `nix develop -c ./run-tests` runs all tests.
- `AOT=static nix develop -c ./dev <namespace>` builds a program in `target/` and runs it. It can
  still compile new sounds, but has no `eval`; `AOT=dynamic` has. Both need libfaust from the Nix
  store. `AOT=... ./run-tests` tests such programs.
- `nix develop -c ./bench` measures compile times, rendering and memory.
- [docs/archive/plan.md](docs/archive/plan.md): archived design and phases. [docs/adr](docs/adr/README.md): decisions and measurements.
- [docs/gotchas.md](docs/gotchas.md): traps worth knowing before editing native code.

## Licence

[Mozilla Public License 2.0](LICENSE). Exported C++ contains some of our support code, which stays
under the MPL. The Faust library code in it has its own licences, listed in the file.
