# ADR: Graph data with named inputs, lowered to Boxes only

- Date: 2026-12-27
- Status: Accepted
- Beads: cljn-faust-s8o.2

## Context

The Signal API reads naturally in `let`-style code, because an input can be named and used
twice. In the Box API two wires are two inputs. But library functions arrive as Boxes, so
the choice of API decides how easily they can be used.

## Evidence

`spikes/signals.jank` compares sample output over 512 frames:

| Graph | Result |
|---|---|
| Gain, one-pole, chained and nested recursion, stereo swap | Box and Signal outputs identical |
| `x*0.8 + x*0.2`, written naively | Box version has 2 inputs, Signal version 1 |
| Same, with an explicit split | Identical |
| Inner loop using the outer loop's variable, named inputs lowered to Boxes | Within 4e-8 of a hand-written loop |
| `fi.lowpass(2)` with computed cutoff and input | Identical to the Faust text version |
| A shared node nested 20 deep (2^20 paths) | 9 ms, against 6 ms for depth 8 |

`sigSelf()` always means the innermost recursion. An imported Box can be turned into Signals,
but the public API has no way to feed it computed input Signals.

## Decision

- User-facing graphs are data with named inputs and named feedback variables.
- Lowering targets Boxes only. Each expression becomes a Box with one input per variable in
  scope; operators split the scope to their arguments. Feedback adds a variable.
- The Signal API isn't used as a front end. Revisit only if lowering can't express something.

## Consequences

- One lowering path to test, and library functions work like any other operator.
- Generated Boxes are full of splits and cuts, so printing the data is the way to debug, not
  printing the Box.
- Not tested: compile time for large graphs with many variables in scope.
