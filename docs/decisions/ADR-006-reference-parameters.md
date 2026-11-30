# ADR-006: Scalar reference parameters

**Status:** Accepted; implemented
**Label:** QL/32-specific (SuperBASIC passes names implicitly by reference; QL/32 keeps by-value as the default)

## Decision

`REF` before a parameter name makes it in/out: `DEFine PROCedure swap(REF a, REF b)`.
The call must pass a bare scalar variable with the same type suffix. Literals,
expressions, arrays and defaults on a `REF` parameter are compile errors.

## Semantics: value-result

The parameter is copied in at the call and copied back to the caller's
variable when the procedure/function returns normally. This needs no stable
pointers into runtime containers, so it works with the current map-based
locals and survives later slot-indexed locals. Consequences: the caller's
variable is not updated mid-call, an error unwinds without copy-back, and
`swap x, x` leaves an unspecified value. True aliasing may replace this once
locals are slot-indexed (roadmap VM phase) without changing valid programs.

## Implementation

Compiler rewrites the argument load to `PushVarRef`; the VM keeps
`RuntimeFrame::refBindings` and writes back in `Return`.
