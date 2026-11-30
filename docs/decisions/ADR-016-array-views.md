# ADR-016: One-dimensional array views

**Status:** Accepted; implemented (roadmap item 12)
**Label:** QL/32-specific. SMSQ/E has array slicing; QL/32 offers only the
call-argument form, with no conformance claim.

## Decision

A call argument of the form `name(first TO last)` passes a window onto a
one-dimensional array. The callee receives an array parameter indexed
`0..last-first` that aliases the original storage.

- Compile time: the argument is compiled to `PushArrayView` (consumes the two
  bounds, produces an `ArrayReference` carrying a window). The parameter rank
  is fixed at 1. The form is recognised only when `name` is a declared global
  or local array, or a numeric parameter; `s$(a TO b)` on a string parameter
  stays a string slice.
- Runtime: frames keep `arrayViews` (local name to offset and length) next to
  `arrayAliases`. Element reads and writes, the store helper and debug EVAL add
  the offset and bound-check against the window length.
- Forwarding or re-slicing a view composes offsets, so nested windows never
  exceed the original.
- Errors: non-integer or reversed bounds, bounds outside the array or window,
  and use on a multi-dimensional array are runtime or compile errors.

## Not included

Views as values (assignment `b() = a(1 TO 3)`), open-ended bounds, string-array
views through string parameters, and multi-dimensional views. Whole-array
copies are deferred.
