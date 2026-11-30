# Olimex smoke test: array views and global lookup cache (2026-11-30)

- Board: `olimex_esp32_sbc_retro` on `/dev/ttyUSB0`, built from `main` after #158.
- Command: `python3 tools/ql32-golden-device.py /dev/ttyUSB0`
- Result: 19/19 golden programs match, including the new `array_views` golden
  (ADR-016: fill/sum/nested/narrowed views, swapped-name regression, out-of-range
  view traps) and a 3000-element global array loop exercising the ADR-015 cache.
- Host and compact builds: 98/98 tests pass.
