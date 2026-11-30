# Olimex sanity check after PR #147 merge, 2026-11-30

Board: Olimex ESP32-SBC-FabGL, `/dev/ttyUSB0` (MAC 7c:9e:bd:e2:98:b4 verified). Image: origin/main
afa54f1 (includes #147), env `olimex_esp32_sbc_retro`, `--upload-port` explicit. FFS not formatted.

Built: yes. Hardware (serial):
- Golden programs: 19/19.
- `MUSIC PLAY "SDC:/alienbr2.mod"` ~100 s: state 1, title "Alien Breed II", POS advances
  (8.3 s, 38.3 s, 68.4 s, 98.4 s), no late-block lines.
- `MUSIC STOP`: state 0, POS 0. Replay works (POS 18.3 s), stop again OK.
- `FREE()` (total,largest,blocks,min) before: 4139571,3997684,20,300; after play/stop/play/stop:
  4127347,3997684,27,326. Largest block unchanged; total down ~12 KB and 7 more blocks
  (fragmentation or cached allocations; not tracked further, no growth test run).
- DMADIAG: not available on the plain retro image, so scanout counters were not read.
  The `_retro_status` soak on the pre-merge #147 build is in `olimex-mod-2026-11-30.md`
  (60.3 fps, 0 late refills).
- VGA picture: not observed (owner not at the board for this run).

Not tested: 2-minute continuous play (ran ~100 s), owner VGA/audio observation, Grand Tour.
