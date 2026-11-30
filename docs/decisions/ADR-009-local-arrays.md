# ADR-009: Invocation-local arrays

**Status:** Accepted; implemented
**Label:** QL/32-specific.

## Decision

`LOCal name(d1[, d2...])` in a definition header allocates an array private to
the invocation. Scalars and arrays may share a `LOCal` list. Bounds are
expressions evaluated when the procedure is entered (parameters are visible);
elements start at 0 or `""`. A local array shadows a same-named global array
inside that definition only, can be indexed, assigned, `READ` into, and passed
as a bare argument to another procedure (aliased like any array argument).

## Implementation

A `LocalArray` opcode allocates under a hidden session key
(`#<depth>:<name>`, preserving the `$` suffix) and aliases the name in the new
frame, reusing the array-parameter alias mechanism. The key is erased on
`Return` and when a trap unwinds the frame. Compile-time rank is tracked per
definition, so rank errors are reported at compile time.

## Limits and risks

- Same 1,000,000-element cap and free-block check as `DIM`.
- Repeated allocation in hot procedures may fragment the heap on devices without PSRAM; typed arrays and slot-indexed storage (roadmap items 7–8) are expected to reduce this.
- An untrapped error that terminates the program does not run the cleanup, as for other frame state.
- Local arrays are always dimensioned in the header block, before executable statements.
