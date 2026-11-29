# Olimex ESP32-SBC-FabGL hardware test, v0.1.2, 2026-11-29

Source: origin/main `82629d9` (v0.1.2 plus #96, #98 and #100). Board: Olimex ESP32-SBC-FabGL Rev B (WROVER, PSRAM,
SD card) on `/dev/ttyUSB0`, 240 MHz, env `olimex_esp32_sbc_retro`. Baseline: `olimex-hardware-2026-11-28.md`.
Serial-driven checks were done by the tester; display and input checks by the owner (marked below). Board left on
`olimex_esp32_sbc_retro` from main, with the common startup splash installed at `SDC:/startup.bas`.

## Status

| Item | Built | Host-tested | Verified on hardware |
|---|---|---|---|
| `olimex_esp32_sbc_retro` v0.1.2 | yes | CTest 95/95 (linux preset) | yes (below) |
| `olimex_esp32_sbc_fabgl_psram`, `olimex_esp32_sbc_fabgl` | not rebuilt for this run | | not flashed |

## Results

| # | Check | Result |
|---|---|---|
| 1 | Boot, banner, `SYSINFO$(0..6)` | pass. Banner `version 0.1.2 compact`; `SYSINFO$` = `0.1.2`, `unknown`, `olimex_esp32_sbc_fabgl_rev_b`, `fabgl-vga 400x300 indexed4`, `ps2`, `ffs,sd`, `vga,ps2,sd,network,ffs,psram,audio`. Owner: `VER` on VGA shows `ql32 0.1.2 compact`; PS/2 typing correct. |
| 2 | Display / capability values per mode | pass. MODE 0/1/2 give `SYSINFO$(3)` and `CAPABILITY("display.width"/"height"/"depth")` = 320x200 / 320x240 / 400x300, depth 4 (live values, #96 holds). `display.backlight` = 0; `TRAP BRIGHTNESS 50` gives ERR 13. |
| 3 | Startup splash | `examples/startup/startup.bas` (1,814 B) installed to `SDC:/startup.bas` (SDC is tried before FFS; no earlier startup existed). Boot log "Running SDC:/startup.bas", no errors. Owner: all five checks pass (centred at 400x300, nothing clipped, prompt typeable). |
| 4 | Golden `tools/ql32-golden-device.py` | 16/16 pass |
| 5 | Image phase 2 | pass: `GGRAB`, `BLITRECT`, `CLONEIMAGE` (clone and original independent, width 40) correct; `TRAP` on `BLIT`/`BLITRECT` with a bad handle gives ERR 2 (v0.1.2 fix works). Owner checked `FLIP` 1/2/3 on VGA with an asymmetric shape: all correct. |
| 6 | `SAVESCREEN` | `SAVESCREEN "SDC:/shot.qimg"` writes 55,264 B: works on retro, so it is a usable alternative to the crashing `SCREEN`. To `FFS:` with `FORCE` it fails with ERR 12 and leaves a 4,096 B partial file (Bugs 2). |
| 7 | `SCREEN` capture | still crashes: `assert failed: uxQueueMessagesWaiting queue.c:2086`, board reboots (Bugs 1). |
| 8 | `HEAP STATS` | still "Heap dump is disabled in this firmware profile"; use `FREE()`. |
| 9 | Heap idle | `FREE(0)/(1)` 4,142,627 / 3,997,684 (11-28: 4,142,391 / 3,997,684). |
| 10 | Storage FFS and SDC | pass: MKDIR, COPY, MOVE, DELETE, RMDIR, FSIZE, FILETYPE all ERR 0 on both. Known: FFS `RMDIR` of an empty directory returns ERR 10 though the directory is gone (virtual directory); `COPY` into a missing SDC directory gives ERR 12. One transient `SD card mount failed: ESP_ERR_INVALID_CRC` on the first boot after flashing; the next reset mounted fine. |
| 11 | `GCOPY` / `WINDOW` | `GCOPY 0,0,40,40,100,100,0` copies exactly (corner pixels 2, 2, and 0 just outside); op 2 (XOR) of identical pixels gives 0; `WINDOW` set and restore OK. |
| 12 | Multitask stress | 6 tasks (2x `st-loop`, 2x `st-churn`, 2x `st-print`) for 190 s: 0 resets, 0 failedalloc, min free 3,992,603; no board reset. After `KILL 2..7` free returns to 4,142,595 / 3,997,684. |
| 13 | Audio load | `KNUCKLE.YM` alone then with 4 busy tasks: `late=0`, `maxGap` 11.6 to 12.3 ms over 860+ blocks. PT3 `TheDome.pt3` plays: `late=0`, `maxGap` 12.4 ms Owner: `KNUCKLE.YM`, `TheDome.pt3` and three `BEEP`s (VOLUME 128/255) audible and clean. |
| 14 | INCLUDE (#98) and Grand Tour | verified on hardware with the #98 build earlier today: relative, `SDC:/...` prefixed includes pass, `..` and `/x` rejected, tour with all scenes from FFS, no errors. Owner re-ran the interactive `showcase.bas` on the final v0.1.2 image: all scenes OK, finishes cleanly. |
| 15 | Break (#100) | owner verified earlier on the #100 build (Ctrl+Pause stops music, prompt visible, picture kept). Owner re-verified on v0.1.2: dirplayer (MODE 1, foreground) Ctrl+Pause stops the music, prompt visible and typeable, last picture stays. |

## Speed (ms, retro, `examples/stress/bench.bas`)

| Test | 2026-11-28 | v0.1.2 | Change |
|---|---|---|---|
| mandel 40x28 | 12,548 | 11,993 | -4% |
| intloop 100k | 10,261 | 8,642 | -16% |
| array 40k | 4,265 | 3,422 | -20% |
| string 5k | 11,154 | 11,805 | +6% |

Single run each (checksum 7678 for mandel unchanged).

## Memory (`FREE(0)/FREE(1)`, bytes)

| State | 2026-11-28 | v0.1.2 |
|---|---|---|
| Idle | 4,142,391 / 3,997,684 | 4,142,627 / 3,997,684 |
| 6 tasks | 3,986,839 | 3,988,495 / 3,866,612 |
| After KILL all | 4,142,575 | 4,142,595 / 3,997,684 |

With the startup splash frozen image loaded, `FREE(2)` = 17 blocks.

## Bugs

1. **`SCREEN` (and YMODEM `capture`) crashes the retro image.** Repro: `SCREEN` at the REPL. Assert in
   `uxQueueMessagesWaiting` (`canvas.waitCompletion` path), reboot. Unchanged since 11-28. Workaround: `SAVESCREEN`.
   Not fixed here (platform driver, out of scope).
2. **`SAVESCREEN` to `FFS:` fails with ERR 12 and leaves a 4,096 B partial file.** Repro: `CLS: INK 2: RECT 10,10,40,30:
   SAVESCREEN "FFS:/shot.qimg" FORCE`. A 400x276 4-bit screen is about 55 KB, and the FFS is 512 KiB with other files,
   so this may be an out-of-space or per-write-size limit; not investigated further. A failed save should remove the
   partial file.

## Owner observation (2026-11-29)

All passed: VER compact, KNUCKLE.YM / TheDome.pt3 / BEEP audible and clean, FLIP, Grand Tour, Ctrl+Pause break.

### PS/2 arrow keys (retro, owner at board)

| Check | Result |
|---|---|
| REPL Left/Right cursor editing | PASS |
| REPL Up recalls the last line; Down | Single-line recall only, by design (`src/ui/line_editor.cpp` keeps one `previousLine_`, Up on an empty line, no Down). Multi-line history is not implemented; not a bug. |
| `INKEY$` in a program (Up/Down/Left/Right) | PASS: returns the names `"UP"`, `"DOWN"`, `"LEFT"`, `"RIGHT"` per LANG-002; `CODE()` of them printed 85 68 76 82 |
| dirplayer Up/Down browse, Enter play, browse while playing, PgUp/PgDn/Home/End | PASS: one row per press, audible, no stuck or doubled keys |

## Not tested

`olimex_esp32_sbc_fabgl` (non-PSRAM, unsupported per owner) and `*_psram_dma_*` envs; `PROGFILE` resume (not present anywhere on main); `DEFAULTS`/`ql32.cfg`; Wi-Fi; the
large compact program memory test (see 11-28 for 1,200 statements); a repeat 3-minute soak at 6 tasks was 190 s.
