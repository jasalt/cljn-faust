# Verification performance

Measured 2026-12-27 in the x86_64 Linux VM (8 logical CPUs, 8 GB RAM, 5 GB verification scope).
These are individual wall-clock observations, not thresholds. See [testing.md](testing.md) for usage.

| Experiment | Observation | Decision |
|---|---|---|
| Nix setup | Ordinary `nix develop -c true` varied from ~0.2 s warm to ~14 s for reevaluation. Reading a resolved Nix profile via `nix print-dev-env` took 0.03 s. | Cache the store environment, not a dump of user environment variables. |
| Quick checks | First profile + two suites 21.4 s; warm serial 10.45 s, paired 7.23 s. | Pair known offline suites, not time-sensitive audio tests. |
| Affected paths | `session.jank` + `compiler.hpp` selected two suites once each, 6.85 s. Unmapped `dev` triggered all 17. | Keep an explicit, conservative fallback. This is not dependency analysis. |
| Full JIT | Warm 177.6 s, 17/17 passed. UI 32.1 s, CLAP 23.4 s, loop 13.1 s. | Report each suite's elapsed time; selection saves more than scheduling alone. |
| Dedicated nREPL | `graph-test` main 4.88 s first, 3.32 s after reloading graph and test; excludes startup and reload. A separate edited namespace returned the new value after `:reload`. | Optional interactive mode only. No daemon or automatic reuse of live state. |
| AOT | `session-test` alone 14.3 s static, 20.1 s dynamic. | Keep clean, serial builds. Only this suite was checked in AOT for the runner change. |

The full runner still checks both exit status and the pass line. A forced 0.1 s timeout on both
parallel workers produced two exit-124 reports and overall exit 1. Two workers fit the memory
scope; more workers, cold simultaneous precompiled-header generation, and other hosts weren't
benchmarked. The graph suite has timing assertions; use serial mode to investigate noise.

## Deferred options

- **Split soak checks from functional checks.** Keep short offline cases separate from paced
  audio, recording and swap stress. Preserve the existing full coverage and explicit xrun checks.
- **Incremental AOT.** `dev` rebuilds because changing an included header can otherwise leave stale
  code. Before reusing artifacts, verify transitive header and module invalidation, compiler/runtime
  identity, flags, and dependency versions. Compare against a clean build after deliberately changing
  a header. A cached Nix profile does not cache a compiled program.
- **Shared AOT test executable.** Measure one dispatcher with a fresh process per suite. Check
  namespace initialization effects, window isolation, and static `eval` exclusions before adopting it.
- **Upstream profiling.** Separate PCH construction, namespace compilation, LLVM and linking time;
  inspect cache keys and disk growth before changing cache policy. Do not clear shared caches as
  part of verification.

The profile key assumes the current flake only uses its locked inputs. Revisit it if shell setup
starts reading other checkout files. Direct `nix develop` remains the reference path.
