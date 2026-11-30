# Tenstar TS-ESP32-S3 retest of origin/main `899641e` — 2026-11-30

Includes PR #161 (KFontTiny) and PR #162 (debug bar). Board: `/dev/ttyACM0`, chip ESP32-S3 (QFN56) v0.2, MAC 3c:0f:02:df:e9:40 verified before each flash (explicit `--upload-port`); FFS never formatted. Baseline: `tenstar-main-retest-2026-11-30.md` (origin/main `5dfc73c`).

## Built
`ql32_tenstar_esp32s3`: RAM 16.0% (52,536 B, was 52,400), flash 52.0% (1,839,837 B, was 1,831,853).
Host tests: not run by me (docs/tests unchanged by this report).

## Verified on hardware
| Check | Result |
| --- | --- |
| Golden programs | 19/19 match |
| Grand Tour (autoSecs=3) | completes ~48 s, no VM errors (benign SPIFFS `rmdir` log) |
| Fonts | `GETFONT(0,5)`=4, `(1,5)`=8, `(5,5)`=95; `FONT 5,0` ok; handle 6 → `unknown font handle` (first user handle 6 is free; `LOADFONT` file not exercised) |
| DEBUGBAR | `"%free %max %blocks %min %task %tasks %uptime %clock %cpuload %diskaccess %music %late %%"` accepted; `%bogus` → `unknown DEBUGBAR keyword %bogus`; `ON`, `DEFAULT`, `OFF` accepted |
| LIST FORMAT | no arg, `3`, `0` accepted; `4` rejected with the syntax message |
| DEFAULTS | `DEFAULTS`, `WINDOW`, `FACTORY`, `FACTORY WINDOW` accepted without error |
| Idle heap | FREE(0)≈2.366 MB, largest block 2,064,372 B (unchanged), 15–18 blocks |
| Memory test, array/channel/graphics | 5/5 cycles each, total and largest recovered; drops 7,348 / 4,120 / 13,584 B (baseline 7,400 / 8,084 / 13,540) |

Benchmarks (ms, TASK from FFS, bar on `%free %max %task/%tasks %cpuload`): 300k loop 4178 / 4175 (was 4170); **100k calls 8167 / 8013 (was 11563, ~-30%)**; fib(20) 2791 / 2795 (was 2817).

## Finding: memory-test debugger case fails (regression from PR #162)
`ql32-memory-test.py` debugger case (`DEBUG <id>`, `WATCH n`, `STATS`, `STEP`, `WHERE`, `DEBUG CONTINUE`) ends with `VM error: debug task is not paused` at `DEBUG CONTINUE`. On 5dfc73c all 5 cycles passed. Now it fails on cycle 4 on a fresh boot, and on cycle 1 in later runs (4 runs on 899641e, also after a reset). Bisect: firmware built at `4d8a7c5` (PR #162 merge, no tiny font) fails identically, so PR #162 is the cause, not the font. The CYD report shows the debugger case passing, so this looks Tenstar-specific. A manual attach/WATCH/STEP/WHERE/CONTINUE on a simple `PAUSE 1` worker raised no error, so the trigger is likely timing/state of the memory-test worker. Not root-caused. No leak: the other three cases recover fully and the largest block is unchanged.

## Not verified
- Visually: the debug bar and Grand Tour were not watched by a person; the screen capture (`ql32-ymodem.py capture`) is the graphics surface only and did not show the bar overlay (it showed the QL32 boot banner).
- Memory-test `combined` case and 3-worker load never ran (aborted by the debugger failure).
- Output of shell commands (`DEBUGBAR`, `LIST FORMAT`, `DEFAULTS`) goes to the display, so only errors/acceptance were observed over serial.
- `LOADFONT`/handle 6, audio (none on this board).

Temporary FFS files removed; board left on `ql32_tenstar_esp32s3` from `899641e`.
