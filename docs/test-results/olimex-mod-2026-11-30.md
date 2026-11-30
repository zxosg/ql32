# Olimex ESP32-SBC-FabGL: PR #147 MOD playback test, 2026-11-30

Board: Olimex ESP32-SBC-FabGL on `/dev/ttyUSB0`. Image: PR #147 (PSRAM-backed MOD
playback, head 8d81cc6) merged with origin/main 5dfc73c, env `olimex_esp32_sbc_retro`
(and `_retro_status` for `DMADIAG`). PR #147 is not merged.

## Status
| Item | Built | Host-tested | Hardware |
| --- | --- | --- | --- |
| #147 merge, retro | yes | not re-run here | flashed |
| Golden programs | | | 19/19 PASS |
| MOD play: alienbr2, beast2_0, technological (SDC:) | | | PASS |
| `MUSIC STATE`/`POS`/`TITLE$` on a MOD | | | PASS |
| "another MOD is loading" | | | PASS |
| Steady-state soak with scanout counters | | | PASS |
| Audible playback (owner) | | | alienbr2 OK |
| Grand Tour | | | not run (see below) |

## Findings
- `MUSIC PLAY "SDC:/alienbr2.mod"`, `beast2_0.mod`, `technological.mod`: `MUSIC STATE()`=1,
  `TITLE$` = "Alien Breed II", "SOTBeast 2", "technological"; `POS` advances; `LEN` is 0 (not
  reported for MODs). Serial telemetry: `late=0`, maxGap about 12 ms for every block window.
- `MUSIC PAUSE` gives state 2, `RESUME` 1, `STOP` 0 with empty title and `POS` 0.
- "Another MOD is loading": a TASK loading a MOD while the REPL started a second `MUSIC PLAY`
  gives `music: another MOD is loading`; no crash and the first load completes.
- Soak, alienbr2.mod, about 250 s to its natural end (state 1 to 0), `DMADIAG` every ~55 s over
  335 s: scanout 60.3 fps in every interval, late-refills 0, spurious-IRQ 0, free internal
  heap flat at 119416 (120176 after the track), no resets. technological.mod (~35 s) matched.
- Owner watched alienbr2.mod on the Olimex: playback OK, picture stable.

## Earlier owner report, not reproduced
During the test the owner reported the VGA signal lost while MOD music played (audio kept
going) and the picture returned once the music stopped. It was not reproduced on the Olimex
over serial or by the owner's later observation. `DMADIAG` shows the scanout DMA kept running
but cannot prove the monitor stayed locked. A second ESP32 (CYD, `/dev/ttyUSB1`) was
connected during the session and briefly received a debug image of this merge by mistake
(upload without `--upload-port`), so the report may have concerned that board. Treat as
unconfirmed; recheck if it recurs, noting board, file and whether a task was running.

## Process notes
- Early `MUSIC PLAY` runs gave "unrecognised music file" because the first uploads went to
  the second board (`/dev/ttyUSB1`), so the Olimex still ran a pre-#147 image. After
  flashing with `--upload-port /dev/ttyUSB0` MODs play. Always pass `--upload-port` when
  two boards are attached. The golden 19/19 run on the Olimex was done on the correct image.
- Grand Tour: the FFS upload over YMODEM was partial (retry limit errors right after a
  reset), so it was not run for this report. The earlier clean ~63 s pass is in
  `olimex-grand-tour-benchmarks-2026-11-30.md`.

## Not tested
PT3/YM control comparison during the same soak, MOD files over 512 KiB, non-"M.K." MODs,
late-block behaviour under multitasking load, Grand Tour on the #147 image.
