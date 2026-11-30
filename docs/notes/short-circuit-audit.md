# Short-circuit `AND`/`OR` audit

Date: 30 November 2026. Static review of `*.bas`/`*.inc` sources (excluding
`docs/`), BASIC embedded in `tests/*.cpp`, the specification and the VM.
Nothing was built or run. Supports [ADR-004](../decisions/ADR-004-short-circuit-logic.md).

## Findings

**Current semantics.** `Op::And/Or/Xor` are binary opcodes: the compiler
(`logicalOr`/`logicalAnd` in `src/language/interpreter.cpp`) emits both
operands, then the VM pops both, requires numeric type, and pushes `1`/`0`
(`src/vm/interpreter.cpp`, `case Op::And`). The result is already boolean, so
the numeric/bitwise-result concern in ADR-004 does not apply.

**Specification conflict.** QL32-LANG-001 (around line 274) states that logical
operators "evaluate both operands from left to right". Short-circuit requires
changing this text; it is a documented contract, not an accident.

**Sources.** 30 candidate lines in `.bas` files plus 4 in C++ tests. None has a
right operand with an observable side effect that a program depends on.

| Location | Right operand | Impact |
|---|---|---|
| `dirplayer.bas:279` `i > 0 AND MID$(p$, i, 1) <> "/"` | `MID$` at `i = 0` | Improved: guard now works |
| `dirplayer.bas:398` `i < total AND RIGHT$(nm$(i), 1) = "/"` | `nm$(i)` index | Improved: avoids out-of-range read |
| `dirplayer.bas:80` `EOF(d) = 0 AND total < 120` | pure | None |
| `dirplayer.bas:30,42,73,149,236`, `musicplayer.bas:61,68,165-245`, `showcase*.bas`, `gt-s04-balls.bas` | comparisons of variables | None |
| `tests/music_tests.cpp:277` `MUSIC POS() > 1 AND MUSIC STATE() = 0` | `MUSIC STATE()` readback, no side effect | None (left is true, still evaluated) |
| `tests/runtime_tests.cpp:1330-1332` | comparisons | None |
| `tests/cli/cli_expression_rules.bas:6` `1 < 2 AND 0 OR 3 XOR 0` | constants | Result unchanged (`1`) |

Not audited: `.bas` files under `data/boards/*` and `examples/` that did not
match, user programs outside the repository, and `INKEY$`/channel reads used
as right operands (none found).

## Additional risks found

1. **Skipped type errors.** Eagerly, a non-numeric right operand raises an
   error even when the left decides the result. With short-circuit it is
   silently skipped. Decide whether the compiler should check types statically
   where possible, and document the runtime behavior.
2. **Bytecode verification and tooling.** The VM has per-opcode switches at
   `src/vm/interpreter.cpp` (lines ~156 and ~257, plus the name table near
   575) for verification/listing/trace. Jumps inside expressions must keep the
   verifier's stack-depth model and the listing/debugger output correct.
3. **EVAL and debugger EVAL.** Both reuse the expression compiler; debug EVAL
   must stay write-free (`tests/debugger_tests.cpp:50`).
4. **`XOR` stays eager**, and `OR`/`XOR` share one precedence level, so
   `a OR b XOR c` mixes short-circuit and eager evaluation; document it.

## Required tests (before or with the implementation PR)

- Right operand not evaluated: division by zero, out-of-range array, `MID$`
  at index 0, user function with a visible side effect.
- Right operand evaluated when needed; result stays `1`/`0`.
- Nested and mixed `AND`/`OR`/`XOR`/`NOT`; existing `cli_expression_rules`.
- Skipped non-numeric right operand (behavior per decision above).
- `TRAP` and session suspension (`INKEY$` continuation) around both operands.
- Inside `IF`, `SELect`, `REPeat WHILE/UNTIL`, `EVAL`, `EVAL$`, and a function
  argument; bytecode verifier accepts the generated jumps.

## Conclusion

Low migration risk in the repository: no program depends on eager evaluation,
and two library guards become correct. The main cost is the spec contract
change and compiler/verifier/debugger work.
