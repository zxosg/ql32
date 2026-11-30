# Olimex Grand Tour and benchmarks — 2026-11-30

## Regression found and fixed
Array views (ADR-016) stored the window inside `ArrayReference`, growing every
`StackEntry` from 40 B to 64 B and `RuntimeFrame` to 344 B. On the Olimex the
Grand Tour then failed with `music: unable to start audio renderer task`.

Fix: `ArrayReference` is `{name}` again (`StackEntry` 40 B); frame view maps are
heap-held on demand (`RuntimeFrame` 296 B); windows travel in a side table
(`viewArguments`) keyed by operand-stack index and consumed at call binding.
`cli_array_views` now also covers two views in one call.

## Results
- Host ctest 98/98, compact ctest 98/98.
- Olimex goldens 19/19 on the fixed firmware (RAM 19.3%, flash 60.8%).
- Grand Tour (`examples/showcase`): clean pass (~63 s) after the fix.

## Benchmarks (Release, user s, best of 5)
| Workload | Before #148 | Now |
| --- | --- | --- |
| 3M global loop | 1.06 | 0.64 |
| 1M calls | 1.14 | 0.74 |
| fib(25) | 0.16 | 0.11 |
| `%` array loop | 0.83 | 0.64 |

A later re-run on a busier host gave 0.72 / 0.86 / 0.13 / 0.74, still faster
than before. String concat has no baseline (`&` is new): 0.87–0.94 s.
