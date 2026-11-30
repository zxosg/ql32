# Olimex smoke test: EXEC and task messaging (2026-11-30)

Board: `olimex_esp32_sbc_retro` on `/dev/ttyUSB0`, firmware built from `main`
after PR #155 (ADR-013 `EXEC`, ADR-014 task messaging).

## Results

- `tools/ql32-golden-device.py`: 18/18 golden programs match, including the new
  `cli_exec_statements` (EXEC statements, enclosing-local scope, trapped error,
  200 repeated EXEC calls).
- Messaging (two uploaded programs, started with `TASK`): a receiver polling
  `MSGCOUNT()` got `hello` and `from 22` in order, ended with an empty mailbox
  (`hello|from 22|0`), and `MSGSEND` to a nonexistent task was trapped with
  `ERR` 15.

## Not verified

- Heap use after many EXEC calls with distinct string literals (host measured
  about 80 bytes per literal, see ADR-013).
- Mailbox-full behaviour on the device (covered by the host scheduler test).
