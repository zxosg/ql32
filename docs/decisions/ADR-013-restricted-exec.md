# ADR-013: Restricted EXEC

Status: Accepted. QL/32-specific; no SMSQ/E compatibility claim.

## Decision

`EXEC statement$` compiles a string at runtime and runs it in the current
session. Only straight-line statements are allowed: assignments, `PRINT` and
command or procedure calls separated by `:`. Control flow (`IF`, `FOR`,
`SELect`, `TRAP`, `RAISE`, `STOP`, `RETurn`), declarations, `INPUT`, `KILL`
and nested `EXEC` are rejected. Fragments are limited to 255 characters and
call depth to the normal limit.

## Rationale

Straight-line code needs no jump or loop-state relocation, so the fragment
reuses the `EVAL` mechanism: it is appended to the live code, run in a dynamic
frame and truncated on return or on trapped-error unwinding. Dynamic frames
see the calling procedure's locals (loads and stores).

## Measured cost

Each distinct string literal in a fragment stays in the text pool. Host RSS
after 20,000 EXECs with distinct literals grew about 1.6 MB (about 80 bytes per
literal); numeric-only fragments showed no growth. No cap is added; programs
should avoid generating unbounded distinct literals.
