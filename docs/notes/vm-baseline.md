# VM baseline (before slot-indexed locals and typed arrays)

Measured on Linux x86-64 at commit `origin/main` after ADR-009 (local arrays).
Host numbers are for relative comparison only; embedded targets must be
re-measured (`esp32_2432s028_spiffs`).

## Timing (`tools/run-vm-benchmarks.py build/ql32 --runs 7`, median)

| Workload | Default preset (no optimisation) | Release (`-DCMAKE_BUILD_TYPE=Release`) |
| --- | --- | --- |
| loops | 0.0705 s | 0.0064 s |
| recursion (200 deep) | 0.0079 s | 0.0033 s |
| procedure calls (20,000 calls, 3 params, 3 locals) | 0.914 s | 0.0473 s |
| array fill (10,000 `%` elements) | 0.0582 s | 0.0059 s |
| string concat | 0.0129 s | 0.0036 s |

`Mandelbrot` needs a graphics service and does not run headless.
The default `linux` preset builds without optimisation; benchmark with a Release build.

Call cost scales linearly (40,000 calls take twice as long) at about 2.4 µs per
call in Release, several times a loop iteration. A call with an empty body and
no locals is roughly half of that, so frame set-up (string-keyed `locals`
map, name lists, alias map) dominates, which is what roadmap item 7 targets.

## Memory (sizeof, x86-64 libstdc++)

| Type | Bytes |
| --- | --- |
| `RuntimeFrame` | 320 (plus heap nodes for each local/alias) |
| `StackEntry` / `Value` | 40 |
| `RuntimeArray` header | 80 |
| numeric array element | 8 (`double`), also for `%` arrays |

A 10,000-element `%` array therefore costs 80 kB payload; Int32 storage
(roadmap item 8) would cost 40 kB.

## After ADR-010

Flat frame locals cut the procedure-calls workload by about 16% (47 → 40 ms for 20,000 calls). Per-instruction dispatch is now the dominant cost.

## Dispatch investigation

Sampling profilers are unavailable here, so a gprof build and A/B timing were used (Release, 3,000,000 iterations):

| Workload | Before | After |
| --- | --- | --- |
| global loop `total = total + i` | 0.82 s | 0.77 s |
| same loop inside a procedure | 0.70 s | 0.59 s |
| 3,000,000 procedure calls | 5.6 s | 4.8 s |

Changes: one instruction fetch per step instead of two, a single local lookup in `Store`, `pop()` moves strings instead of copying them, and user-procedure calls reuse the argument scratch vector. Roughly 10–15% overall.

Remaining cost is spread out rather than concentrated: about 25–30 ns per instruction, with string-keyed hashing for globals and `FOR` state (`std::map`), `Value` copies through the variant, and per-step checks. The next meaningful gains need slot-indexed variables (including globals) and a cheaper `FOR` state, not further micro-tuning.

### Second pass

Fast paths for numeric `+ - *`, comparisons, scalar `Store` and copy-free `Load`; inner-`FOR` cleanup now walks only the tail of the ordered `forStates` map. Interleaved A/B on a loaded machine (best of 3, user seconds, 3,000,000 iterations):

| Workload | Before | After | Change |
| --- | --- | --- | --- |
| global loop | 1.13 | 0.95 | -16% |
| loop inside a procedure | 0.91 | 0.74 | -19% |
| procedure calls | 5.82 | 4.75 | -18% |

Absolute numbers are inflated by machine load; only the ratios are meaningful. Combined with the first pass the dispatch loop is about 25-30% faster than before this investigation. Remaining cost: string-hashed globals and per-call frame construction.

## Targets for items 7 and 8

- Item 7: no hash lookups or per-local heap nodes on call; call cost at least halved in the procedure-calls workload; `RuntimeFrame` smaller than 320 B.
- Item 8: `%` arrays use 4 B/element; all existing tests pass unchanged; `OPTION` single-precision semantics unchanged.

## After ADR-011

Int32 storage for `%` arrays met the item 8 target: 4 B/element; a 900,000-element `%` array peaks at 9.1 MB RSS instead of 12.5 MB.
