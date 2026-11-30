# ADR-008: `&` string concatenation

**Status:** Accepted; implemented
**Label:** QL/32-specific. SuperBASIC spells concatenation `&`; QL/32 adds that spelling but, unlike SuperBASIC, does not coerce numbers, so no SMSQ/E conformance claim is made.

## Decision

`a$ & b$` concatenates two strings. It parses at the same level as `+` and `-`
(left-associative) and emits a dedicated `Concat` opcode. Both operands must be
strings; a number is a runtime type error. `+` continues to concatenate.

## Lexing

`&H` and `&B` introduce radix literals. They are literals only when every
alphanumeric character following the prefix is a valid digit of that base
(`&H1F`, `&B101`). Otherwise `&` is the operator, so `a$&b$` and `a$ &Hello$`
concatenate. Residual ambiguity: `a$ &Bad$`-style text whose run is all valid
digits (e.g. `&Bed`, `&Head`) is read as a literal; put spaces around `&`.

## Consequences

- No change to existing programs: previously `&` was only valid as a literal prefix.
- Syntax highlighting in `LIST FORMAT` follows the same rule.
- Verified by `testAmpersandConcatenation` (including EVAL and type errors).
