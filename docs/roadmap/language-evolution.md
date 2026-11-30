# Language evolution roadmap

Policy: [ADR-003](../decisions/ADR-003-language-first-evolution.md). Language
first; the VM follows. All proposals are recommendations until their ADR or
QL32-LANG update is accepted. Status: `planned` unless noted.

| # | Item | Label | Depends on | ADR / spec |
|---|------|-------|------------|-----------|
| 0 | Baseline: build/test status, heap, frame size, call benchmark | – | – | – |
| 1 | Short-circuit `AND`/`OR` (default) — implemented | QL/32-specific | audit | [ADR-004](../decisions/ADR-004-short-circuit-logic.md) |
| 2 | Default (optional) procedure parameters — implemented | QL/32-specific | – | ADR pending |
| 3 | Explicit `REF` scalar parameters | QL/32-specific | 2 (call contract) | ADR-006 — implemented |
| 4 | Writable string slices (`a$(1 TO 5) = ...`) | QL/32-specific (no SMSQ/E conformance test yet) | – | ADR-007 — implemented |
| 5 | `&` string concatenation (alongside `+`) — implemented | QL/32-specific (SuperBASIC spelling, strings only) | – | [ADR-008](../decisions/ADR-008-ampersand-concatenation.md) |
| 6 | Invocation-local arrays — implemented | QL/32-specific | 3 | [ADR-009](../decisions/ADR-009-local-arrays.md) |
| 7 | VM: slot-indexed locals and parameters — flat frame locals implemented; slot-indexed variables (incl. globals, FOR state) kept as a future speed-up; global lookup cache added | internal | 2, 3, 6 | [ADR-010](../decisions/ADR-010-flat-frame-locals.md), [ADR-015](../decisions/ADR-015-global-lookup-cache.md), [baseline](../notes/vm-baseline.md) |
| 8 | VM: typed numeric arrays — `%` arrays use Int32 (implemented; Float64 otherwise) | internal | – | [ADR-011](../decisions/ADR-011-typed-numeric-arrays.md) |
| 9 | Include-once implemented; library-local data deferred (needs a module-scope design) | QL/32-specific | – | [ADR-012](../decisions/ADR-012-include-once.md) |
| 10 | Bounded `EXEC` | QL/32-specific | text-pool growth measured | Done: [ADR-013](../decisions/ADR-013-restricted-exec.md) |
| 11 | Task messaging | QL/32-specific | – | Done: [ADR-014](../decisions/ADR-014-task-messaging.md) |
| 12 | One-dimensional array views | QL/32-specific | 7, 8 | ADR-016 — implemented |

## Debug bar follow-ups

User-defined layout (`DEBUGBAR "%free ..."`) is implemented; remaining ideas (all QL/32-specific):

- Accept the format form from BASIC programs and from `TASK` with `KTaskSupervisor` (currently `ON|OFF` only).
- Task names (`%taskname`) in addition to task numbers; name for `%music`.
- Per-board default layouts and a persisted layout setting.

## Per-item definition of done

- Spec updated (QL32-LANG-001/002 and language reference).
- Compiler and VM tests added; Linux build and tests pass.
- Compatibility label stated; SMSQ/E claims have a reference and conformance test.
- Showcase/library impact audited.
- Embedded (`esp32_2432s028_spiffs`) smoke test after each phase.

Each item is tracked as a GitHub issue linked here.
