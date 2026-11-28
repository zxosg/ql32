# Olimex ESP32-SBC-FabGL hardware test, 2026-11-28

Source: origin/main `39bd2ad` (PR #95) plus the display-info fix below. Board: Olimex ESP32-SBC-FabGL Rev B
(WROVER, 8 MB PSRAM, SD card present) on `/dev/ttyUSB0`, 240 MHz. Run unattended: nothing needing eyes or ears was
judged by the tester (see "Needs owner observation"). Baselines: `olimex-retest-2026-11-23.md`,
`tenstar-hardware-2026-11-28.md`. Raw data: `olimex-hardware-2026-11-28.json`
(`tools/ql32-olimex-bytecode-memory.py`).

Not flashed: `olimex_esp32_sbc_fabgl` (non-PSRAM variant): built only. `*_psram_dma_*` test envs: not touched.
Board left on `olimex_esp32_sbc_retro`.

## Status

| Item | Built | Host-tested | Verified on hardware |
|---|---|---|---|
| `olimex_esp32_sbc_retro` (PSRAM-DMA single-framebuffer scanout, runtime MODE 0/1/2) | 2,086,445 B flash, 63,388 B RAM | CTest 93/93 (linux preset) | yes, most of the plan |
| `olimex_esp32_sbc_fabgl_psram` (legacy FabGL) | 2,084,661 B flash | | boot, display info, SCREEN capture, bench only |
| `olimex_esp32_sbc_fabgl` | 2,043,857 B flash | | not flashed |

Flash grew about 126 KB since 2026-11-23 (1,959,105 B).

## Results (olimex_esp32_sbc_retro unless noted; debug bar ON in all runs)

| # | Check | Result |
|---|---|---|
| 1 | Flash, boot to REPL | pass. `VER` is a screen-only command; `PRINT VER` is not a function (prints 0). `SYSINFO$(0..6)` = `0.1.0`, `unknown`, `olimex_esp32_sbc_fabgl_rev_b`, display, `ps2`, `ffs,sd`, `vga,ps2,sd,network,ffs,psram,audio`. The `compact` suffix in VER was not checked (VER prints to VGA only). |
| 2 | Display info | bug found and fixed (see Bugs 1). After fix: boots 400x300, `SYSINFO$(3)` = `fabgl-vga 400x300 indexed4`, `CAPABILITY("display.width"/"height"/"depth")` = 400/300/4, follows MODE 0/2 (320x200, 400x300). `BRIGHTNESS 50` raises the trappable error "display backlight is not adjustable" (ERR 13); `CAPABILITY("display.backlight")` = 0. `GWIDTH()x GHEIGHT()` = 400x276 (console strip excluded). Legacy env: 320x200 indexed3, correct. |
| 3 | Input | serial typing, line editing and the REPL: pass. PS/2 keyboard, INKEY, arrow keys: needs owner observation. |
| 4 | `examples/startup/startup.bas` | uploaded to `FFS:/startup.bas`. Retro: not visually checked. Legacy FabGL env, captured with `SCREEN` at boot: 320x200 logo, version, free memory and platform lines are horizontally centred (logo spans x 78..245 of 320) above the console. |
| 5 | Heap idle (`FREE(0)/(1)/(2)`) | retro 4,142,391 / 3,997,684 / 23 blocks (4,152,275 on 2026-11-23). Legacy 4,215,847 / 4,063,220. `HEAP STATS` is disabled in this profile ("Heap dump is disabled"), so `FREE()` is used. |
| 6 | Golden (`tools/ql32-golden-device.py`) | 16/16 pass. `ql32-olimex-bytecode-memory.py` also ran: DIM 60k/150k/450k OK, 1,000,001 gives "array allocation limit exceeded", as before. |
| 7 | Multitasking stress, 3 min soak | pass: no reset, no assert, no failedalloc. 6 tasks (st-loop, st-churn, st-print, mandelbrot, st-loop, st-churn), then 190 s soak with 12 tasks alive (a previous run's tasks were not reset, because opening the port with pyserial here did not reset the board): free flat within 0.7 KB. After `KILL` of all tasks free returned to 4,142,575 (idle 4,142,863) and largest block to 3,997,684. |
| 8 | Speed (`examples/stress/bench.bas`) | see table below. |
| 9 | Storage | FFS and SDC both pass: MKDIR, write, FSIZE (10 B), FILETYPE, COPY wildcard, overwrite refused (ERR 12), COPY FORCE, MOVE, wildcard DELETE FORCE, RMDIR FORCE. Differences: FFS directories are virtual (RMDIR after the files are gone gives ERR 10 "not found"); on SDC `COPY` into a directory that does not exist fails ("storage write open: No such file or directory"), where FFS creates it. `CAPABILITY("sdc")` = 1. FFS file transfer by YMODEM works. |
| 10 | Audio | `BEEP 200,880`, `VOLUME 128`, `MUSIC PLAY` of `Bosconia1.vtx` (VTX) and `DESTINY.YM` (YM): no errors. With 4 to 6 busy tasks: `late=0` and `maxGap` 11.6 to 12.6 ms for the 1,000+ blocks logged, so no buffer underruns. Audibility and glitches by ear: needs owner observation. PT3 not tested. |
| 11 | Grand Tour (`examples/showcase`, `autoSecs = 8`) | ran all 8 scenes without a serial error and with no leak (free 4,139,323 after, idle 4,142,8xx). Scenes were not seen. INCLUDE needed the files on `SDC:/`, see Bugs 3. |
| 12 | Compact bytecode, large program, WINDOW/GCOPY | 1,200-statement program costs 64,800 B (idle 4,142,391, in program 4,077,591) against 269,256 B on 2026-11-23. Freed completely after kill. `WINDOW` OK. `GCOPY` was tested with a wrong syntax guess (parse error), so GCOPY is not verified. MODE 0/1/2 cycles: 12 idle cycles and 12 cycles with a running task all succeeded (2026-11-23: MODE 2 failed with a task running). |

### Speed (ms, `bench.bas`, debug bar on, 240 MHz)

| Workload | retro (DMA) | legacy FabGL | Tenstar (as given) | CYD |
|---|---:|---:|---:|---:|
| Mandelbrot 40x28x24 | 12,548 / 12,594 | 9,992 | 5,138 | not measured |
| 100k integer loop | 10,261 / 10,292 | 10,691 | 3,185 | not measured |
| 40k array stores | 4,265 / 4,272 | 2,169 | 1,175 | not measured |
| 5k string concat | 11,154 / 11,657 | 7,317 | 6,229 | not measured |

The Olimex is 2 to 3 times slower than the Tenstar in the integer loop. The retro image is slower than legacy FabGL in
the array and string cases (display scanout and refill work share the CPU/bus with the VM).

### Memory (`FREE(0)/FREE(1)`, retro, tasks running)

| Scenario | free / largest |
|---|---|
| idle | 4,142,863 / 3,997,684 |
| 1 task | 4,136,483 / 3,997,684 |
| 2 tasks | 4,127,647 / 3,997,684 |
| 3 tasks | 4,066,031 / 3,932,148 |
| 4 tasks | 4,002,211 / 3,866,612 |
| 5 tasks | 3,995,243 / 3,866,612 |
| 6 tasks | 3,986,839 / 3,866,612 |
| after killing all | 4,142,575 / 3,997,684 |

## Bugs

1. **Display info wrong on retro (fixed in this PR).** `SYSINFO$(3)` and `CAPABILITY("display.width"/"display.height"/"display.depth")`
   were a static "320x200 indexed3" in `src/platform/fabgl_vga/main.cpp`, while the retro image boots 400x300
   (indexed4) and MODE changes it. Repro: boot retro, `PRINT SYSINFO$(3)`. Fix: a `LiveDisplaySystemInfo` wrapper reads
   the current display mode. Verified on hardware after the fix (400x300 indexed4, then 320x200 after `MODE 0`).
2. **`SCREEN` / `ql32-ymodem.py capture` crashes the retro image (not fixed).** The REPL command `SCREEN` asserts
   (`uxQueueMessagesWaiting queue.c:2086`) and reboots the board. Backtrace:
   `screenCaptureSource()` -> `canvas.waitCompletion(true)` -> `BitmappedDisplayController::primitivesExecutionWait()`.
   The FabGL canvas is not running in the DMA scanout image. Out of scope: the retro path needs a capture reader for the
   packed framebuffer. It works on `olimex_esp32_sbc_fabgl_psram` (230,454 B BMP at 320x240).
3. **INCLUDE on Olimex resolves in the SD root (to be confirmed, not fixed).** With the Grand Tour files on `FFS:/` (and
   `CD "FFS:/"`) `RUN` fails with `INCLUDE "gt-layout.bas": storage: file not found`. With the files on `SDC:/` it ran.
   The `examples/showcase/README.md` instruction "copy to FFS:/" does not work on this board.
4. `HEAP STATS` is unavailable on this profile (needs `QL32_HEAP_DIAGNOSTICS`). `DEBUGBAR` does not persist across reboots.
5. Opening the serial port from pyserial with default settings did not reset the board during these runs, so tasks
   from earlier runs kept running between scripts. Reboot with `REBOOT` for a clean state.

## Needs owner observation

- VGA picture at 400x300 (retro) and 320x200 (legacy): sync stable, no flicker or tearing, colours correct, centred.
- Startup splash on the retro image (boot with `FFS:/startup.bas`): logo and text centred; no overlap with the debug bar.
- PS/2 keyboard: typing, Shift, Backspace, arrow keys (history and cursor), `INKEY`, a held key with a task running.
- Audio from GPIO25: `BEEP 200,880`, `MUSIC PLAY "SDC:/Bosconia1.vtx"`, a YM file; level OK, no clicks, and no glitches
  with `st-loop` and `mandelbrot` tasks running.
- Grand Tour on the retro image: the 8 scenes (files on `SDC:/`, `CD` not needed); note which look wrong. Scene 7
  uses real file commands on FFS and SDC.
- VGA blink during FFS writes (known from 2026-11-23) was not re-checked.

## Not tested

PT3 playback, `GCOPY` (wrong syntax guess), PS/2, VGA output, `olimex_esp32_sbc_fabgl` (non-PSRAM) on hardware, the
`_psram_dma_*` experimental envs, WiFi / `NETTIME$`, the 30-minute soak (3 minutes run), the speed run with the debug
bar off, a CYD baseline, FORMAT (never run, by rule).
