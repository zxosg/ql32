# Tenstar TS-ESP32-S3 retest of origin/main — 2026-11-30

Firmware: `ql32_tenstar_esp32s3` built from origin/main `5dfc73c` (PR #160), no other PRs.
Board identified as the Espressif USB-JTAG device (MAC 3C:0F:02:DF:E9:40, `/dev/ttyACM0`); flashed with an explicit `--upload-port`. The flash filesystem was not formatted; only app partitions were written.

## Built
- RAM 16.0% (52,400 B), flash 51.8% (1,831,853 B of 3,538,944).

## Verified on hardware
- Boot: `QL/32 Tenstar ESP32-S3 ready, version 0.1.2 compact`, storage ready, `FFS:/startup.bas` ran, `BASIC REPL ready (USB serial)`.
- Golden programs (`tools/ql32-golden-device.py /dev/ttyACM0`): **19/19 match**, including `array_views`, `exec_statements`, task messaging.
- Memory test (`ql32-memory-test.py --load-workers 3`, 5 cycles each of array, channel, graphics, debugger, combined): passed; total and largest block recovered every cycle, idle baseline drift at most -480 B, largest block constant at 2,064,372 B. (The tool labels the board profile `esp32_2432s028`; this is a tool default, not the board.)
- Idle heap afterwards: FREE(0)=2,357,187, FREE(1)=2,064,372, 22 blocks; same largest block as the earlier Tenstar baseline (no heap regression found).
- Grand Tour (`examples/showcase`, `autoSecs = 3` copy): ran to completion in ~42 s with no VM errors, then returned to the prompt. Only log noise: `rmdir(): rmdir is unnecessary in SPIFFS` (scene 8, benign). Audio scene is text-only (no audio on this board).
- Benchmarks (`TASK` from FFS, no contention, identical across 3 runs; ms):

| Workload | Tenstar |
| --- | --- |
| 300k global loop | 4170 |
| 100k function calls | 11563 |
| fib(20) | 2817 |

No same-board baseline from before the ADR-004..016 work exists, so no before/after comparison; Olimex figures are host-side only and not comparable.

## Not verified
- Visual/listening checks: no one watched the ST7789 and screen capture was not available on this target; the Grand Tour's on-screen rendering is unconfirmed (only serial/VM completion).
- Direct REPL `PRINT` goes to the display, not USB serial (serial only echoes); output was read via `PRINT #<OPEN(2)>`.

Temporary files uploaded to FFS were deleted. Board left on origin/main `ql32_tenstar_esp32s3`.
