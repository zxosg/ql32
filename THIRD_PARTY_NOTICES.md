# Third-party notices: music playback

This notice records music-playback projects consulted during development. It is
not a list of linked or bundled runtime dependencies. The QL/32 AY, YM, PT3,
SQT, and MOD playback implementations are maintained in this repository. The
projects below were used as format or behavioral references; no player source
code from them is included in QL/32.

## Behavioral and format references

- **ZXTune** — Vitamin/CAIG, [repository](https://github.com/vitamin-caig/zxtune).
  Used to cross-check AY/YM sound behavior. Upstream project license: LGPL-3.0.
  No code copied or linked.
- **ST-Sound** — Arnaud Carré, [repository](https://github.com/arnaud-carre/StSound)
  and its [MIT license](https://github.com/arnaud-carre/StSound/blob/main/LICENSE).
  Used as a reference for YM playback behavior. Copyright © 2021 Arnaud Carré.
  No code copied or linked.
- **OpenMPT/libopenmpt** — OpenMPT Project and contributors,
  [repository](https://github.com/OpenMPT/openmpt). Used only to compare
  selected ProTracker MOD effect behavior during development. Upstream license:
  BSD-3-Clause. It is not a QL/32 build or runtime dependency, and no code was
  copied or linked.
- **ProTracker 3 / Vortex Tracker II** — Sergey V. Bulba,
  [AY/YM homepage and Vortex Tracker materials](https://bulba.untergrund.net/main_e.htm).
  Format and player-behavior reference for the independent PT3 implementation
  and its note-period tables. No player source code copied.
- **SQ-Tracker / Ay_Emul behavior** — S. V. Bulba,
  [AY/YM homepage and Ay_Emul materials](https://bulba.untergrund.net/main_e.htm).
  Behavioral reference for the independent SQT player. No player source code
  copied.

## Considered, not included

- **libayemu** — [repository](https://github.com/gasman/libayemu), GPL-2.0.
  Evaluated as a possible AY/VTX implementation, but not used. No code copied,
  linked, or distributed.

## Music files

Redistributable music samples are not currently included in this repository.
The binary tracks previously kept under `examples/music/` were removed pending
confirmation of their individual redistribution rights and complete composer,
source, and license attribution. Qualification downloads are local-only and
ignored by Git. A music file's format does not grant permission to redistribute
the composition or its samples.

This notice does not set or replace the license for QL/32 itself, and it does
not grant rights to music files kept locally by developers.
