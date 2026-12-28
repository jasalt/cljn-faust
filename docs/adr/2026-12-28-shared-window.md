# One window for the REPL and exported plugins

Status: accepted, 2026-12-28. Replaces the Qt window of 2026-12-27 (`live-ui`, in Git history).

## Context

The first window was made with Qt, in ClojureNative. It couldn't move into exported plugins, which
contain no ClojureNative, and a plugin with Qt can clash with a host's own Qt. `../planet-synth` has
a plugin window made with Dear ImGui and Pugl.

## Decision

- The controls are C++ (`gui/panel.hpp`), drawn with Dear ImGui in a Pugl window (`gui/window.hpp`).
  The REPL window and plugins share both files. Parts are adapted from `../planet-synth`.
- `scripts/build-gui` builds `target/gui` when sources change; `dev` runs it. The JIT sees only
  `gui/live.hpp`, without ImGui, Pugl or X11 names.
- The REPL window has a thread that runs no Clojure code. It reads the engine for each frame. Watches
  on `synth/playing` and `synth/last-error` tell it what plays and what failed.
- `write-plugin!` takes `:gui? true`. The default stays a plugin that needs only the CLAP headers.
- A plugin's window runs on the host's main thread, from the host's timer. Changes go to the host
  through a queue as gestures and values, in `process` or `flush`.
- X11 only, embedded windows only. On Wayland it needs XWayland.

## Evidence

`ui-test` sends mouse and key events to the real window on a virtual screen, in the JIT and both AOT
modes. `clap-test` embeds two instances in `clap_gui_host.cpp`: dragging, gestures, a host that
refuses events, automation, resizing, hiding, closing during a drag and reopening.

`spikes/qtractor-gui` opens two plugin windows in Qtractor 1.6.4. Dragging changes the values that
Qtractor saves, the window follows a resize, and closing and reopening three times works.
clap-validator reports no failures for the two plugins with windows that it was given.

| | Time or size |
|---|---|
| Opening the first window, JIT | 0.5 s (Qt: 5.5 to 5.8 s) |
| The same, AOT dynamic and static | 0.23 s, 0.09 s |
| `bass.clap` without and with a window | 72 KB, 1.3 MB |

These are single runs, with software drawing.

## Consequences

- No Qt and no `ui` shell. `close!` is no longer final.
- Pugl and ImGui are linked statically with hidden symbols. A plugin with a window also needs the
  system's libGL and libX11; one built in the dev shell refers to those in the Nix store.
- No keyboard for notes, no display scaling, no custom layouts.

Not tested: a real desktop, a GPU driver, a person using the mouse, XWayland, hosts other than
Qtractor. The Qtractor test had a stand-in for the ALSA sequencer and played no notes.
