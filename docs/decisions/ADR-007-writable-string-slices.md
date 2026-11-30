# ADR-007: Writable string slices

**Status:** Accepted; implemented
**Label:** QL/32-specific. SuperBASIC allows slice assignment into fixed-length strings; QL/32 strings are dynamic UTF-8, so a replacement of a different length resizes the string.

## Decision

`name$(a TO b) = expr$`, `name$(TO b)`, `name$(a TO)` and `name$() = expr$`
replace the selected code points of a scalar string variable. Ranges use the
read-slice rules (one-based, inclusive, code-point indexed, end clipped, bad
range is a runtime error). The right side must be a string.

`name$(n) = expr$` keeps meaning array-element assignment, because arrays and
scalar strings cannot be told apart reliably at compile time inside
definitions. A single character is replaced with `name$(n TO n) = ...`.

## Implementation

The compiler emits `Load name$`, the bounds, the value, `StringSliceSet`,
then an ordinary `Store`, so locals, globals and `REF` parameters work
without new code. `StringSliceSet` edits the popped string in place with
`std::string::replace`; no whole-string copies are made.

## Consequences

Appending past the end is not supported (use `+`). Slice assignment on string
array elements is not supported.
