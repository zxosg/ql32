# The Grand Tour, phases 3 to 6 (CYD and Tenstar)

Scenes: 0 boot, 1 palette, 2 fonts, 3 twins (binary64 vs single), 4 parallax (`GCOPY`), 5 four tiles, 6 non-blocking UI, 7 sound (BEEP and VTX), 8 file commands, 9 language features, 10 end.

| Check | CYD (ESP32-2432S028) | Tenstar (ESP32-S3) |
| --- | --- | --- |
| Full hands-free tour reaches THE END | pass | pass |
| Free memory at start -> end (leak check) | 104948 -> 105516 | 2344667 -> 2344803 |
| Largest block at end | 34804 | 2031604 |
| Sound scene | plays (largest 9K, failedalloc 0, musiclate 0) | skipped gracefully (no audio) |
| File scene | FFS: and SDC: (SD present) | FFS: only (SDC: steps skipped) |
| Golden programs | 16/16 | 16/16 |

`GCOPY` (CYD, 320x60 strip, 4-bit window): 14 ms before, 1.9 ms after for even pixel shifts; 3-layer frame with present 97 ms -> 58 ms.

Host: ctest and sanitized ctest 93/93; four PlatformIO builds succeed. Debug bar was on for device runs. Olimex and LilyGO are not hardware-verified.
