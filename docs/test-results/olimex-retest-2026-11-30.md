# Olimex retest on current main, 2026-11-30

Board: Olimex ESP32-SBC-FabGL (MAC 7c:9e:bd:e2:98:b4 verified, `/dev/ttyUSB0`).
Commit: origin/main 899641e (includes tiny font #161 and debug bar #162). Env
`olimex_esp32_sbc_retro`, flashed with `--upload-port /dev/ttyUSB0` (RAM 19.4%, flash 61.1%).
FFS was never formatted.

| Check | Built | Host-tested | Hardware |
| --- | --- | --- | --- |
| retro build | yes | not re-run here | boots, `SYSINFO$(0)` 0.1.2, `SYSINFO$(3)` fabgl-vga 400x300 indexed4 |
| Golden programs | | | 19/19 |
| Grand Tour (autoSecs=3) | | | ran to the end, no VM error (needed an empty `SDC:/gtdemo`) |
| Benchmarks (bench.bas, 240 MHz) | | | mandel 7745 ms, intloop 4129, array 1631, string 11678 |
| `FREE()` | | | total 4139095, largest 3997684, 22 blocks, min 308 |
| DEBUGBAR keywords | | | all-keyword format accepted ("Debug bar ON"); `%bogus` rejected; DEFAULT, ON, OFF work |
| Tiny font (5) | | | `GETFONT` width 4, height 8, line height 8 (normal font 6x12) |
| `LOADFONT` | | | first handle is 6; `GETFONT` of a 5x8 spleen font reports 5x8 |
| DEFAULTS / WINDOW / FACTORY WINDOW | | | accepted; `DEFAULTS ALL WINDOW` gives the usage error |
| LIST FORMAT 3, DEFAULTS | | | accepted; the printed value goes to the VGA only, not read back |

## Notes
- Benchmarks are slower than the Tenstar baseline in the plan (mandel 5138, intloop 3185,
  array 1175, string 6229) and than my earlier Olimex run; the bench run here was on the
  retro image with the debug bar off. No earlier same-config Olimex figures were
  re-measured, so treat as a new baseline rather than a regression.
- Over serial only echo and channel output show; DEBUGBAR rendering, LIST FORMAT output,
  and Grand Tour scenes need owner observation (VGA).
- `GETFONT(KFontTiny)` with one argument gives "incorrect argument count" (needs a handle
  too); `FONT 5` also errors on argument count as written. Not investigated.
- Not tested: soak, multitasking stress, audio audibility, PS/2 input, MOD/#147.
