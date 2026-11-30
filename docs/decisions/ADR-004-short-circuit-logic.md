# ADR-004: Short-circuit `AND` and `OR`

**Status:** Accepted; implemented (`AndJump`/`OrJump`/`Truth` opcodes)
**Date:** 30 November 2026
**Label:** QL/32-specific (diverges from SMSQ/E eager evaluation)

## Decision

`AND` and `OR` evaluate their right operand only when it can affect the
result. This is the default. `XOR` always evaluates both operands.

```
IF x <> 0 AND 100/x > 5 THEN PRINT "OK"
```

Operands may call functions, read channels or touch hardware, so skipping the
right side is observable and is the point of the change.

## Required semantics (to settle in QL32-LANG-001 before implementation)

- The result stays numeric `1`/`0`, as today. QL32-LANG-001 currently states
  that both operands are evaluated and must be amended.
- A skipped right operand is not evaluated or type-checked (see
  [audit](../notes/short-circuit-audit.md)); an evaluated one must be numeric.
- Compile with conditional jumps, not new VM state; `IF`, `SELect`,
  `REPeat WHILE/UNTIL` and `EVAL` share the same expression compiler.
- Stack checkpoints for `TRAP` and suspended sessions remain consistent when
  the right operand is skipped or raises an error.

## Risks

1. Silent behavior change for programs relying on right-operand side effects.
2. Bitwise/numeric-result ambiguity of `AND`/`OR`.
3. `XOR` is asymmetric with `AND`/`OR`.
4. Documented divergence from SMSQ/E.
5. Jump-patching bugs in nested conditions, `TRAP` and suspension.
6. Existing tests and showcase programs may depend on eager evaluation.
7. No eager form remains unless one is added.

## Mitigations

- Audit tests, showcase and library sources for right-operand side effects first.
- Tests: value results, nesting, errors and `TRAP`/suspension in the right operand.
- Changelog and migration note; consider a temporary `OPTION EAGER` escape.
