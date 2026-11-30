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

## Targets for items 7 and 8

- Item 7: no hash lookups or per-local heap nodes on call; call cost at least halved in the procedure-calls workload; `RuntimeFrame` smaller than 320 B.
- Item 8: `%` arrays use 4 B/element; all existing tests pass unchanged; `OPTION` single-precision semantics unchanged.
