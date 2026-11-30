# ADR-015: Global variable lookup cache

**Status:** Accepted; implemented (partial roadmap item 7)
**Label:** internal; no language change.

## Decision

Full compile-time slot indices were judged too invasive (REF binding, `EVAL`
and `EXEC` frames, the debugger, INPUT and `LIST GLOBALS` all address globals
by name, and `Instruction` is tuned for embedded size). Instead the VM keeps
`variables_` and adds a 64-entry direct-mapped cache from an instruction's
interned name pointer to the variable's map node. `unordered_map` nodes have
stable addresses, so a hit skips string hashing. A hit also checks that the
cached key equals the name, so a pooled address reused after a program change
cannot return the wrong variable. The cache is cleared with `variables_`.

Used by `Load`, scalar `Store`, `ForNext` and the shared store helper. Locals
are unchanged (name comparison in flat frames, ADR-010).

## Measured effect (Linux, Release, user seconds, best of 5)

| Workload | Before | After |
| --- | --- | --- |
| 3,000,000-iteration global loop (`total = total + i`) | 0.56 | 0.47 |
| 1,000,000 procedure calls (2 params, 1 local, 1 global update) | 0.71 | 0.68 |

Global-heavy loops are about 15% faster; calls gain little because locals and
frame set-up dominate. Memory cost is 1.5 KB per interpreter.

## Deferred

True slot indices for locals and globals remain a future option; array views
(roadmap item 12) do not strictly need them and may proceed on name-based
storage.
