# Olimex smoke test: built-in 4x8 Atari-small font (2026-11-30)

- Board: `olimex_esp32_sbc_retro` on `/dev/ttyUSB0`, built and flashed from the `jan-pal-add-atari-small-font` branch.
- Golden suite: `python3 tools/ql32-golden-device.py /dev/ttyUSB0` — 19/19 programs match.
- Font checks over the serial REPL: `GETFONT(KFontMetricWidth, 5)` = 4, `GETFONT(KFontMetricHeight, 5)` = 8,
  character count = 95; `FONT 5,0` is accepted; handle 6 is rejected as an unknown font.
- Visual check: the `KFontTiny` text was displayed correctly on VGA output.
- Host build: 98/98 tests pass.
