# Olimex test of the language-evolution roadmap — 2026-11-30

Source: origin/main after PR #151 (roadmap items 1–6 and 8, flat locals, dispatch
fast paths, Int32 `%` arrays). Board: Olimex ESP32-SBC (PSRAM) on `/dev/ttyUSB0`,
flashed with `olimex_esp32_sbc_retro`. Raw data:
[olimex-roadmap-2026-11-30.json](olimex-roadmap-2026-11-30.json).

## Build

`olimex_esp32_sbc_retro`: flash 2,147,217 B (60.7%), RAM 63,404 B (19.3%).
Was 1,959,105 B on 2026-11-23.

## Hardware

- Flash and boot OK.
- Golden programs: the 16 previously portable programs pass (`tools/ql32-golden-device.py`).
  The `abbreviations` program is not portable to this harness (known artifact); the
  JSON from the memory script records this older list only.
- New golden `cli_roadmap_features` (short-circuit AND/OR, `&`, `REF` swap, default
  parameter, string slice assignment, local array, `%` array of 20,001 elements,
  loop) matches the host output on the device (separate `ql32-golden-device.py roadmap_features` run: `PASS`, 1/1; not in the JSON).
- DIM: 60k/150k/450k numeric elements allocate and read back; 1,000,001 gives
  "array allocation limit exceeded"; a 2000-element string array is OK.
  Same as 2026-11-23.

## Heap (FREE(0) total, bytes)

| Measure | 2026-11-23 | Now |
| --- | ---: | ---: |
| Idle free | 4,152,275 | 4,142,351 |
| Free after kill (tiny / big / array) | 4,152,023 | 4,141,963 / 4,141,963 / 4,141,935 |

Idle free is about 10 KB lower, in line with the larger firmware. No leak after
task kill.

## Unverified

- `%` arrays use Int32 storage on host (ADR-011); the device DIM sizing test above
  uses numeric arrays, so the 4-byte saving was not measured on hardware.
- On-device speed was not benchmarked; the 25–30% speed-ups are host measurements.
- VGA output was not visually checked.
