# ADR-010: Flat per-frame locals (first step of slot-indexed locals)

**Status:** Accepted; implemented (partial roadmap item 7)
**Label:** internal; no language change.

## Decision

`RuntimeFrame::locals` changes from `std::unordered_map<std::string, Value>` to
`FrameLocals`, a vector of name/value pairs with linear lookup and storage
reserved on call. Frames hold a handful of names, so this removes hashing and a
heap node per local/parameter on every call. Semantics are unchanged; the
debugger still sees names.

## Measured effect (Linux, Release, 200,000 calls of `benchmarks/procedure_calls.bas`)

0.51 s → 0.43 s (about 16%). The item-7 target of halving call cost is **not**
met: profiling shows per-instruction dispatch (about 22 instructions per call
at roughly 50–100 ns each on the host) dominates, not frame construction.

## Deferred

Compile-time slot IDs (`LOAD_LOCAL n`) are postponed. They would remove the
remaining name comparisons but need changes to REF binding, `EVAL` frames and the
debugger, for a gain bounded by the numbers above. A dispatch-cost investigation
(per-instruction checks, `instructionAt` indirection) is the better next VM step.
