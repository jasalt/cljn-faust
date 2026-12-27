# Can ClojureNative run part of the audio callback?

Research plan, 2026-12-27 · Beads `cljn-faust-wly` · **Yes for one kernel at `-O2`, on the null driver. It is not measurably faster than C++, so [C++ stays](adr/2026-12-27-cpp-audio-callback.md). Not tried on a sound card.**

Can we write a numerical kernel in ClojureNative and call it from an ordinary, unregistered
native thread with no dependency on the Clojure runtime, while matching C++ output and timing?
Answer separately for JIT, dynamic AOT and static AOT. An AOT-only result is useful, but is not
permission to run that code from the live REPL. A documented **no** is a successful result.

## Boundary and existing evidence

`native/cljn_faust/engine.hpp`: PortAudio's `pa_callback` and the paced null driver call
`engine::render`. The callback receives borrowed buffers. It advances the clock, splits blocks
at note boundaries, mixes slots, ramps gain, clips stereo output and publishes scope and recording
data. C++ owns the voices and queues. Compilation, allocation and reclamation stay off this path.
Keep this implementation as the default and oracle. Do not register an audio thread with the GC,
call a Var, or re-evaluate code while a pointer to that code is in use.

The [swap ADR](adr/2026-12-27-state-across-swaps.md) reports about 0.33 ms median for **the whole
alignment search** in the JIT and 0.06 ms at `-O2`, not for one correlation. The [loop ADR](adr/2026-12-27-note-loops.md)
measures dense scheduling. Neither measures ClojureNative kernels. The engine's `:max-block-ms`
is elapsed time inside `render`; it does not include late callback entry. Null-driver xruns and
PortAudio's reported underflows/overflows are different observations. Record both separately.

## 1. Offline baseline (`wly.1`)

The standalone `spikes/rt_kernels.jank` and `spikes/rt_kernels.hpp` harness calls production
`likeness` and `voice::line_up` directly. Entry point: `./dev rt-kernels baseline`.
For the output loop, start with a test-only reference and compare against captured engine output
before considering extraction. No audio device is needed.

| Order | Contract | Cases and checks |
|---|---|---|
| A | `float(const float*, const float*, int)` like `cfaust::likeness` | 256 coarse and 1024 full samples. Identical, inverted, DC-shifted, scaled, unrelated, silent, near the variance floor and phase-shifted periodic inputs. Compare scores and the selected lead offset, including the 0.5 acceptance threshold. |
| B | `float(const float*, float*, int, float gain, float step)` | Interleaved stereo gain and clipping, returning final gain. Advance once per frame **before** scaling both channels. Test 0, 1, 7, 64, 100, 128 and 256 frames, rising/falling ramps, signed zero, clipping boundaries and asymmetric channels. Split a 1000-frame driver buffer without restarting the ramp. |
| C | Whole search using A; then stereo mix/crossfade if justified | 321 coarse scores and up to nine fine scores per search. Include aligned and opposing phases, near ties, swaps during fades and a batch of six replacements. Keep the one-search-per-driver-block rule. |

Use deterministic ramps, impulses and seeded noise; record seed and input hashes. Preallocate
inputs, outputs, guard regions and timing arrays. Vary inputs and consume a checksum outside the
timed section to detect dead-code elimination. Match the engine's floating-point environment
(including denormal flushing), compiler flags and evaluation order. No fast-math. Check guard
regions and input immutability. Require bit equality for simple gain/clipping and absolute score
error ≤ 1e-5 for finite correlations; investigate any changed offset or acceptance decision even
within tolerance. Test subnormals, infinities and both NaN signs in native fixtures only; never
box NaN results. Compare exceptional classifications with the reference, not a numeric tolerance.

### First measurements: 2026-12-27, `b1c2f78`

[Raw EDN](benchmarks/2026-12-27-rt-correlation.edn). Run these separately in `nix develop`:

```sh
./dev rt-kernels baseline
JANK_FLAGS=-O2 ./dev rt-kernels baseline
AOT=dynamic ./dev rt-kernels baseline
AOT=static ./dev rt-kernels baseline
```

One run per mode on the VM control thread. All numbers below are microseconds, including clock
reads (empty control median 0.020 µs). Direct and volatile-pointer calls used 100,000 samples
of timing data each; whole searches used 10,000. Each measurement followed 1,000 warm-ups.

| Mode | 256 direct / pointer median | 1024 direct / pointer median | Search median | Search p99.9 | Search max |
|---|---:|---:|---:|---:|---:|
| Default JIT | 0.901 / 0.871 | 3.477 / 3.446 | 318.696 | 1678.488 | 1898.548 |
| JIT `-O2` | 0.180 / 0.181 | 0.662 / 0.642 | 57.579 | 82.407 | 592.169 |
| Dynamic AOT `-O2` | 0.180 / 0.180 | 0.641 / 0.642 | 60.705 | 186.985 | 610.924 |
| Static AOT `-O2` | 0.181 / 0.190 | 0.671 / 0.651 | 58.351 | 214.189 | 739.520 |

Optimised JIT search median was 5.5× faster than default. No consistent direction for pointer
cost; do not infer zero overhead. Default JIT search alone exceeded the 64-frame budget at
p99.9. This was **not** an audio run; elapsed times include possible VM descheduling. No
allocation or GC probes were active. The direct and pointer checksums matched across modes.
All 321 coarse-grid offsets selected the expected point in the seeded lead; an unrelated window
was rejected. Score checks covered silence, scaling, inversion, DC offset, variance floor,
subnormals, infinities and both NaN signs. No exceptional result was boxed.

### Gain and alignment fixtures, `57aeaf8`

[Raw EDN](benchmarks/2026-12-27-rt-gain.edn), same commands. All four builds passed. The
standalone gain loop, including rising and falling ramps, matched actual engine capture bit for
bit for stereo `[2.0 -0.75]` at all eight lengths above. Zero frames checked no writes. The
1000-frame case used one driver block, split internally. Input and output canaries stayed intact.
The timed kernel excludes Faust, scope and recording. Median ns per 64/128/256-frame call via a
volatile pointer: default JIT 671/1372/2675; `-O2` JIT 70/121/231; dynamic 70/130/231; static
70/130/240. These are single-run elapsed times including clock reads, not throughput estimates.

The production search rejects exactly 0.5 and accepts the fixture just above it. For a repeating
64-frame saw ramp it tracked 62 of 64 phases exactly. **Phases 62 and 63 picked phase 0**:
coarse ties select the first offset and the fine scan cannot look left of zero. The fixture records
this baseline, not a desired behaviour. See `cljn-faust-gk8`; audibility not tested.
**Since fixed**, and the search made faster: see the [swap ADR](adr/2026-12-27-state-across-swaps.md). The
measurements in this document are of the old search. During initial
fixture development a failing JIT run hit the memory cap (exit 137); a standalone C++ run exposed
the unexpected offsets. Do not infer the cause of the memory growth from this observation.

### Instrumentation controls

`spikes/rt_controls.hpp` deliberately calls unsafe functions on the registered main thread only.
Build and inspect it separately from timing runs (in the dev shell):

```sh
for mode in dynamic static; do
  AOT=$mode ./dev rt-controls
  objdump -dC --disassemble='rt_controls::positive()' target/aot-$mode/rt-controls/program
done
```

Both optimised programs printed `rt-controls done`. Both disassemblies showed `malloc`, `free`,
`operator new/delete`, `GC_malloc/free`, `pthread_mutex_lock/unlock` and `jank::runtime::current_time`.
The GC and runtime calls were direct, **not** through the PLT, so library interposition alone is
insufficient. These are positive targets, not tested dynamic probes. Require actual detection in
stage 3 before trusting zero counts. Do not run these controls on unregistered threads.

## 2. Can the compiler emit a usable entry point? (`wly.2`)

First run on the **control thread**. Compare the same algorithm in these forms:

1. Existing inline C++ and the same C++ through a fixed native function pointer (dispatch cost).
2. Idiomatic ClojureNative `defn` as an offline comparison, not presumed callback-safe.
3. Explicit native types, local arithmetic and pointer access via `cpp/` interop. Investigate
   `../clojurenative/book/src/cpp-interop/dsl.md` for type/value expressions; don't assume the
   DSL can define an unboxed function. A C++ body hidden in a header is still the C++ baseline.

For each version record compiler revision, runtime, optimisation, actual emitted signature and
how the entry point is obtained. Compare default JIT and `JANK_FLAGS=-O2` separately; `./dev`
uses `-O2` for AOT. Inspect emitted IR or generated C++ and disassembly including callees
(`nm -C`, `objdump -drC` on the AOT program). Investigate available JIT dump support first;
AOT disassembly cannot establish JIT safety. Save exact commands and annotated excerpts.

**Stop a variant here** unless a typed native caller can invoke it with only raw pointers and
scalars, with known code lifetime and bounded work. Reject boxing, GC roots or safepoints,
thread attachment, Var lookup, runtime dispatch, lazy compilation, throwing paths, static
initialization guards, locks and uninspectable callees. No casts between incompatible signatures.
An unavailable inspection path is inconclusive, not a pass. If nothing qualifies, write the ADR
now, mark downstream tasks blocked or superseded and retain C++.

### Result, 2026-12-27: a plain `defn` no, a macro yes

`spikes/rt_abi.jank` has `cfaust::likeness` in two ClojureNative versions, both run on the control
thread only (compiler `5e6b01ef1`):

- **object**: a `defn` using native types and `cpp/` operators. Its loop is unboxed, but the function
  is still `extern "C" object_ref name(object_ref)`. Arguments and result go through a global struct.
- **typed**: `defkernel` in `spikes/rt_kernel_macro.jank` turns a small set of Clojure forms (`let`,
  `loop`/`recur`, `if`, arithmetic, `aget`, `sqrt`) into the text of one C++ function for `cpp/raw`,
  with signature `float(float const *, float const *, int)`. The algorithm is written in Clojure
  forms, but Clang compiles it as C++. ClojureNative's own function codegen is not involved.

| Mode | object | typed |
|---|---|---|
| Default JIT | rejected | **inconclusive**: one callee not identified; about 1.3x C++ time |
| JIT `-O2` | rejected | **eligible** for stage 3 |
| Dynamic AOT `-O2` | rejected | **eligible** for stage 3 |
| Static AOT `-O2` | rejected | **eligible** for stage 3 |

**Why object is rejected.** The caller must pass and receive runtime objects, and the code reads the
runtime's global `nil`. In the JIT there is also no code until the first call: `pin` returned false
before it and true after. That first call compiles C++ under a lock.

**What typed contains at `-O2`.** Its only call is `sqrtf`, as in the C++ `likeness`. The call is on
the branch for a negative or NaN argument, which the variance check before it rules out. No GC,
runtime, allocation, lock or thread-local access appears in the function. Both AOT programs are
linked `BIND_NOW`, so the first call does not resolve a symbol. In the JIT, the call goes through a
table whose slot already held the address of `sqrtf`.

**Scores.** Typed equalled C++ in all 1024 offsets at both sizes, in all modes. Object differed in 286
(256 samples) and 289 (1024), by at most 1.5e-8; it calls the `double` square root. Both passed
`check_scores`, including exceptional inputs.

**Time.** Range of five medians in ns, 100,000 calls each, clock reads included. [Raw
EDN](benchmarks/2026-12-27-rt-abi.edn).

| Mode | Samples | C++ | object | typed |
|---|---:|---:|---:|---:|
| Default JIT | 256 | 892-922 | 3627-3647 | 1162-1212 |
| | 1024 | 3476-3497 | 14208-14338 | 4569-4618 |
| JIT `-O2` | 256 | 180 | 181-190 | 180 |
| | 1024 | 641-651 | 651-652 | 641-651 |
| Dynamic AOT | 256 | 180 | 190 | 180 |
| | 1024 | 650-651 | 661-662 | 651 |
| Static AOT | 256 | 180 | 190-191 | 180-190 |
| | 1024 | 651-681 | 661-691 | 651-671 |

**Lifetime.** A search of the compiler's `jit` sources found no code that unloads compiled functions,
so a pinned pointer should stay valid until exit. This is from reading, not from a test. Keep the
rule: never redefine a kernel while its pointer is in use.

**Not established.** Behaviour on an unregistered thread, allocation counts from working probes, and
tail latency under GC or compilation. Only `likeness` was tried, not the gain loop, which writes
through a pointer and needs a form `defkernel` does not have.

To reproduce, in the dev shell (`mkdir -p /tmp/abi` first):

```sh
./dev rt-abi /tmp/abi
JANK_FLAGS=-O2 ./dev rt-abi /tmp/abi
AOT=dynamic ./dev rt-abi /tmp/abi   # the build peaked at 4.1 GB
AOT=static ./dev rt-abi /tmp/abi
objdump -D -b binary -m i386:x86-64 /tmp/abi/typed.bin   # up to the first ret
objdump -d --disassemble=_ZN6rt_abi14typed_likenessEPKfS1_i target/aot-static/rt-abi/program
JANK_FLAGS=-O2 ./dev rt-abi /tmp/abi 491 414   # sizes from objdump: names the JIT's callees
```

## 3. Isolated native worker (`wly.3`)

Only after the audit, run a separate process with an ordinary `std::thread` and no device.
Resolve and pin executable code on the control side. Pass stable buffers and a fixed typed
pointer, join the worker before unloading code or destroying state. Start with one call on a
fresh worker; report cold and steady-state separately. No printing or dynamic containers in the
worker loop. Use an external timeout for hangs and crashes.

- **Instrumented build:** count per-thread allocations and frees (C, C++ and GC entry points),
  blocking calls, runtime transitions and unexpected syscalls. Validate probes with deliberate
  allocation, lock and runtime calls in a separate safe control fixture. Report interception
  gaps, including inlined or hidden symbols. Require zero forbidden calls on the worker, even
  on first use. Check buffer lifetimes and races in separate sanitizer runs where supported.
- **Timing build:** disable instrumentation. Use a native monotonic clock, measure timer overhead,
  warm up for 1000 calls and collect at least 100,000 calls per variant per run. Batch tiny
  operations for throughput, but measure individual searches and blocks for latency. Alternate
  baseline/candidate order over five paired runs. Repeat under concurrent REPL allocation,
  forced GC and libfaust compilation, following `spikes/concurrent.jank`. Never redefine the
  candidate itself. Record p50, p99, p99.9, maximum, CPU time and missed deadlines per run.
- **Proposed gate:** no correctness or safety failures; median and p99.9 for a complete search
  or output block no more than 10% above matched pointer-call C++ in at least four of five pairs.
  Report all outliers. If noise dominates or baseline misses deadlines, repeat under controlled
  load and mark unresolved results inconclusive. A fast average cannot offset a safety failure.

### Result, 2026-12-27: the typed kernel passes in all three builds

`spikes/rt_worker.jank` calls `typed_likeness` on a plain `std::thread` that the GC reports as not
registered. No audio device was opened. Code: `1ece736`. [Raw EDN](benchmarks/2026-12-27-rt-worker.edn).

**Safety.** The probe single-steps one call with the CPU's trap flag, so it also sees direct and JIT
calls. On the main thread it found every target in `rt_controls.hpp` (`malloc`, `free`, `new`,
`GC_malloc`, mutex lock, runtime) and a deliberate syscall. On the worker, the first call in the
process and four more (noise, silence, NaN, infinity) each made **no calls and no syscalls**, about
11,800 instructions for 1024 samples, with the same score as C++.

**Time.** One run is 100,000 complete alignment searches per version, alternating C++ and typed every
100 searches, on a fresh thread. The table gives typed divided by C++ over five runs. *Busy* means
forced GC and allocation on the main thread plus continuous libfaust compilation on another;
the JIT and dynamic builds also ran `eval`. Static AOT cannot.

| Build | Load | Median ratio | p99.9 ratio | Runs within 10% |
|---|---|---:|---:|---:|
| JIT `-O2` | none | 0.996-1.000 | 0.928-1.100 | 4/5 |
| | busy | 0.998-1.000 | 0.953-1.064 | 5/5 |
| Dynamic AOT | none | 1.003-1.005 | 1.001-1.074 | 5/5 |
| | busy | 1.003-1.006 | 0.947-1.111 | 4/5 |
| Static AOT | none | 1.002-1.005 | 0.996-1.031 | 5/5 |
| | busy | 1.003-1.005 | 0.907-1.025 | 5/5 |

The gate was four of five. Earlier JIT runs of the same kernel gave 4/5 idle (then aborted, see
below), and 5/5 idle and busy. Medians were about 60 µs idle and 66 µs busy for both versions.
Single searches above the 1.333 ms budget for 64 frames were rare and hit both versions: one C++
in the table's runs; two typed, and one of each, in the earlier runs. The worker had normal
priority in a VM and was preempted in every run.

**Problems on the way.**

- The first busy run aborted with `free(): invalid next size`. The spike had not called
  `use_classic_numbers` before compiling with libfaust. Without that call it aborted again; with it,
  every run passed. The kernel is not implicated. The [locale gotcha](gotchas.md) can thus also
  show up as a crash, not only as wrong code.
- In AOT builds, code from `cpp/raw` in one module was undeclared in another. A kernel must be
  defined in the module that uses it; `deflikeness` does this.

**Not established.** Real-time priority, a real or null audio driver, block deadlines, sanitizer runs,
and kernels other than `likeness`. The trace covers five calls, not every input. No case for replacing
the C++ follows from this: the typed version is as fast, not faster.

```sh
JANK_FLAGS=-O2 ./dev rt-worker
AOT=dynamic ./dev rt-worker
AOT=static ./dev rt-worker no-eval
```

## 4. Integration and decision (`wly.4`)

Try one passing kernel at a time behind an opt-in test build. Select its pointer once before
starting the driver; change it only after stopping and joining. Keep C++ responsible for the
PortAudio ABI, timing, atomics, queues, scope, recording, voice retirement and Faust calls.
Do not move scheduling or voice allocation based on numerical-kernel results. Those require
separate bounds and ownership studies. A fully ClojureNative callback is a separate decision.

At 48 kHz the budgets are **1.333, 2.667 and 5.333 ms** at 64, 128 and 256 frames respectively.
Measure render duration and callback entry lateness separately using preallocated native traces.
Run paired C++/candidate trials with silence, steady output, 16 dense loop slots, repeated
recompiles, phase alignment, routing and recording. Include GC/compile stress and a 10-minute
paced null-driver soak per supported block size. Require no deadline misses, xruns, new bad
samples, audio-thread frees or dropped recording frames; target p99.9 render time below 75% of
the budget. Confirm `swap-test` level bounds and `loop-test` exact frames, including short blocks.
A baseline failure is not grounds to relax the threshold.

Run `./verify full` and targeted `AOT=dynamic` and `AOT=static` checks per [testing.md](testing.md).
Then request a low-volume Fedora host A/B run of `cljn-faust.listen`, especially step 4, with
actual sample rate, device, block sizes and PortAudio stats. No host evidence means no deployment
recommendation. Keep the C++ fallback. Do not change the default without a separate review.

### Result, 2026-12-27: works on the null driver, no reason to adopt it

`spikes/rt-null` builds against a patched **copy** of `engine.hpp`, in which both score calls in
`line_up` go through a pointer. The pointer is chosen while audio is stopped. The production engine
is unchanged. [Raw EDN](benchmarks/2026-12-27-rt-null.edn).

**Output.** In JIT `-O2`, dynamic AOT and static AOT, 30 swaps of a filtered saw gave the same output
hash with either kernel, and `swap-test` and `loop-test` passed with both.

**Load.** All 16 slots: 14 dense loops, a reverb, and a tone routed into it that is recompiled about
every 60 ms, while recording. *Busy* adds allocation, forced GC and `eval` (no `eval` in static AOT).
Five pairs of 10 s runs per cell. The driver thread was not registered with the GC.

| Build | Frames | Missed deadlines, C++ / typed | Worst p99.9 render, share of budget | Pairs within 10%: swaps, busy |
|---|---:|---:|---:|---:|
| JIT `-O2` | 64 | 70 / 59 | 0.23 | 5/5, 5/5 |
| | 128 | 0 / 0 | 0.23 | 4/5, 4/5 |
| | 256 | 0 / 0 | 0.25 | 3/5, 5/5 |
| Dynamic AOT | 64 | 3 / 7 | 0.38 | 3/5, 4/5 |
| | 128 | 0 / 0 | 0.32 | 2/5, 4/5 |
| | 256 | 0 / 0 | 0.27 | 2/5, 4/5 |
| Static AOT | 64 | 87 / 90 | 0.37 | 3/5, 5/5 |
| | 128 | 0 / 0 | 0.30 | 3/5, 5/5 |
| | 256 | 0 / 0 | 0.25 | 4/5, 4/5 |

No run had bad samples, audio-thread frees or dropped recording frames.

- **128 and 256 frames:** no missed deadline with either kernel. The typed kernel also ran 10 minutes
  busy at each size in JIT `-O2`: 225,318 and 112,649 blocks, about 5,000 searches each, no misses,
  p99.9 at 0.25 and 0.22 of the budget, longest render 2.2 of 2.7 ms and 3.0 of 5.3 ms.
- **64 frames: fails the no-miss gate**, for C++ too (160 misses against 156, in about 227,000 blocks
  each). In all but four of these blocks the render itself fitted the budget and the thread had
  started late. No render used more CPU time than the budget. So this VM can't judge 64 frames, and
  no soak was run there.
- **The 10% gate is inconclusive.** 21 of 90 pairs failed it: 17 on p99.9 and 4 on the median, the
  worst median ratio being 1.16. Over all pairs the middle median ratio was 1.01. C++ compared with
  itself in dynamic AOT also failed 5 of 20 pairs, all on p99.9; its median ratios were 0.87 to 1.09.
  A 10 s run has only about 1,900 to 7,500 blocks, so p99.9 rests on two to eight of them.

**Not established.** A sound card, a real-time priority thread, default JIT, soaks in AOT builds,
separate silent or steady workloads, sanitizer runs, other kernels.

```sh
spikes/rt-null check                       # in the dev shell; AOT=dynamic or static as usual
spikes/rt-null loops typed                 # or cpp
spikes/rt-null pairs 128 10 5              # frames, seconds, pairs; add no-eval for static AOT
spikes/rt-null soak 128 600
AOT=dynamic spikes/rt-null same 128 10 5   # C++ against itself
```

**What would reopen this:** a kernel that must change at the REPL, or one that is awkward in C++. Then
start with the null driver at 128 frames, use runs long enough for p99.9 and compare C++ with itself
first. Before any use, A/B it on the Fedora host.

## Evidence to publish

Save raw EDN summaries under `docs/benchmarks/` with revision, CPU/VM, OS, compiler and Faust
versions, flags, workload, seed, sample rate, block size, repetitions, warm-up, timing units,
percentiles, maxima, probe coverage and failures. Run one timing job at a time, outside the live
REPL. Write a dated ADR with a per-mode decision (eligible, rejected, inconclusive), the first
failed gate, reproducible commands, untested paths and rollback. Finite tests cannot prove a
hard real-time guarantee. Draft upstream reports only for isolated reproducible compiler issues.
