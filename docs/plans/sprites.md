# Sprites and bitmap blitting: design note

Status: design only, nothing implemented. Written against `origin/main` (after #110 dirty-rect `GUPDATE`).
Numbers marked "estimate" are not measured; measured figures are from
`docs/test-results/showcase-phase3-6-2026-11-29.md` and `docs/notes/showcase-language-gaps.md`.

## 1. What exists today

| Command | Form | Notes |
|---|---|---|
| `LOADIMAGE(path$)` | returns handle | QIMG v2, indexed 4-bit, embedded 16-colour RGB palette; max 2048 px per side, 1 MiB. Handle is session-owned. |
| `BLIT [#win,] h, x, y [, transparentIndex]` | draws image | One optional colour key (a source-palette index) skipped per pixel. Source colours map to the nearest colour of the active display palette per pixel. The whole image is validated before drawing; clipping to the window is handled by the validation/draw path. Obeys `GUPDATE 0`. |
| `UNLOADIMAGE h` | frees | |
| `GCOPY [#win,] sx,sy,w,h,dx,dy [,op [,fill]]` | window-to-window rectangle copy | Overlap-safe, clipped, ops copy/OR/XOR/AND-NOT. Fast nibble paths on the CYD: 1.9 ms for an even 320x60 strip, 2.7 ms odd. No colour key, so it cannot copy with transparency except via op 1/3 tricks. |
| `GUPDATE [0\|1]` | batching | `0` suppresses present, bare form presents the changed rectangle only (#110): about 3 ms for small changes vs about 41-52 ms for a full 320x180 frame on the CYD. |

Gaps relevant to sprites: no way to read pixels back into a buffer (no "get image"), so there is no
save-under today; `BLIT` has one colour key and no mask; the palette mapping is nearest-colour per pixel on every
blit (verify cost; it may be cached per handle); an image reader is held per handle, so whether pixels are
streamed from storage on each `BLIT` or cached must be checked in `src/runtime` before relying on blit speed.
That single fact decides how fast option A below is.

## 2. Bouncing circles with bitmaps

`examples/showcase/gt-s04-balls.bas` currently erases and redraws each ball with two `CIRCLE x,y,6,1` calls
(ink 0 over the old position, then the colour). Three balls = six filled circles per frame, then `GUPDATE`.

Candidate replacement: one 13x13 QIMG per ball colour (or one image with three palette indices), drawn with
`BLIT h,x,y,0` (index 0 = transparent), and erased by a `RECT` of paper over the old 13x13 box (plain rectangle fill,
cheaper than a circle fill). Per ball per frame: one `RECT` erase + one `BLIT`.

Cost comparison (estimate, to be measured on the CYD before committing):

| Step | Filled circle r=6 | Rect erase + 13x13 BLIT |
|---|---|---|
| Erase | circle fill (about 110 px, scanline spans) | `RECT` 169 px |
| Draw | circle fill | 169 source pixels, palette mapping + colour-key test |
| Work per pixel | span fill, very cheap | per-pixel decode and map, more expensive |

A scanline-span circle fill is already cheap, so blitting is **not obviously faster for a 13x13 ball**. Bitmaps win when
the shape is complex (shading, outline, text-like glyphs, many colours) or large, and when the draw path is a straight
nibble copy. The honest recommendation: measure `BLIT` 13x13 vs `CIRCLE` on the CYD (a 20-line BASIC benchmark with
`TICKS()`), and only switch the demo if BLIT is at most about as slow. Switching gives a nicer visual (shaded balls), not
necessarily speed. With #110 the present cost is already small, so the draw cost dominates.

## 3. Sprite facility

### Requirements
Define from a bitmap; move/show/hide; automatic background save-under and restore; z-order; transparency; clipping;
cooperate with `GUPDATE 0` dirty rectangles and with task windows.

### Core algorithm (per window)
Each sprite keeps: image handle, position, visible flag, z, and a save-under buffer of the pixels it covers.
`SPRITE UPDATE` (one call per frame) does:
1. For sprites that moved or changed, in **reverse z order**: restore the saved background rectangle.
2. In **z order**: save the background under the new rectangle, then draw the image with the colour key.
3. Present the union of old and new rectangles (a single dirty rectangle, matching #110).

Overlapping sprites need restore in reverse draw order and save in draw order, otherwise a sprite saves another
sprite's pixels. Doing all restores first, then all saves/draws, handles this correctly.

### RAM (CYD)
At 4 bits per pixel the save-under costs w*h/2 bytes. About 100 KB heap is free, with music and spill budgets to protect.

| Sprite | Image (cached) | Save-under | Total |
|---|---|---|---|
| 16x16 | 128 B | 128 B | about 0.3 KB |
| 32x32 | 512 B | 512 B | about 1 KB |
| 64x64 | 2 KB | 2 KB | about 4 KB |

Proposed limits: 16 sprites per session, 64x64 maximum (about 64 KB worst case; typical 8 sprites of 16x16 is
2-3 KB). Allocate the save-under lazily at first `SHOW`, free at `HIDE`/delete, and fail with a trappable
out-of-memory error instead of aborting. Never one large block (fragmentation, gap 17).

### Palette (4-bit)
Display windows are 4-bit indexed. The save-under stores display indices, so restore is an exact copy with no
palette conversion. Convert the image to display indices **once at define time** (cache), not per draw. If the display
palette changes later (`PALETTE`), the cached image is stale: either re-map on a palette change event or document
"redefine after a palette change". Recommend the latter for v1. Transparent key: reuse the `BLIT` source-palette index.

### Interaction with tasks and windows
Sprites belong to a window (default: the current one) and draw only into that window's canvas. Task windows are
separate canvases composited over the director's (gap 21), so a sprite in the director cannot appear over a tile and
must not save pixels from under one. Rule: a sprite never crosses its own window bounds (clipped); a task using sprites
has its own sprite list in its own window. Sprites are freed with the session. If the window is resized or the mode
changes, all sprites hide and their save-under is discarded.

### Boards
- CYD (4-bit canvas, SPI present): main target; the cost model above applies.
- Tenstar (ESP32-S3, PSRAM, larger heap): same API; limits can be raised (32 sprites, 128x128) via a profile constant.
- VGA (FabGL / Olimex): the canvas format differs (framebuffer/packed modes), so the draw and save/restore must go through
  the same platform-neutral window pixel interface as `GCOPY`/`BLIT`, not touch display types. If a window format
  cannot read back pixels, `SPRITE` reports "unsupported" via `CAPABILITY("display.sprites")` (1/0).

## 4. Native versus BASIC library

| | BASIC `INCLUDE` library | Native |
|---|---|---|
| Needs | pixel read-back (`GGET`/`GPUT`) or `GCOPY` from a hidden window as save-under store | nothing new in BASIC |
| Save-under | `GCOPY` from the window into an off-screen band (costs a full canvas row of RAM) or per-sprite scratch windows | internal 4-bit buffer, exact size |
| Speed | BASIC loop per sprite per frame plus several commands: about 1-2 ms per sprite (estimate) | one call per frame, one dirty-rect |
| z-order and overlap | written in BASIC, tedious | in C++, correct by construction |
| RAM | extra windows and interpreter variables, more than native | 16x16 sprite about 0.3 KB |
| Effort | 1-2 days, needs a small `GGET`-like command anyway | 3-5 days |

A pure BASIC library built only from today's commands is **not possible** without a way to read pixels back (the
save-under). The smallest enabling step is the same primitive either way: `GCOPY` into an off-screen window, which
already exists but costs RAM. So the choice is between two builds of the same idea; a library first would prove the
API cheaply but waste RAM.

## 5. Recommendation

1. Measure first (half a day, CYD): time `BLIT` 13x13 vs `CIRCLE r=6`; check whether `BLIT` caches pixels or streams
   from storage. Update the demo only if BLIT is not slower. Needs the board (ask for the port).
2. Implement **native sprites**, window-scoped, with the single-dirty-rectangle update, 16 sprites / 64x64 default.
3. Skip the BASIC-library variant, because it needs a pixel read-back primitive and costs more RAM.

## 6. API sketch

```basic
s% = SPRITE(h%, transparentIndex)      ' define from a LOADIMAGE handle, returns sprite id
SPRITE POS s%, x, y                    ' move (takes effect at SPRITE UPDATE)
SPRITE SHOW s% / SPRITE HIDE s%
SPRITE Z s%, z                         ' higher z drawn on top
SPRITE UPDATE                          ' restore old, save new, draw, present dirty rect
SPRITE DELETE s%                       ' free sprite and its save-under
x = SPRITEX(s%) : y = SPRITEY(s%)      ' queries
hit = SPRITEHIT(a%, b%)                ' bounding-box overlap (cheap, useful for games)
CAPABILITY("display.sprites")          ' 1 supported, 0 not
```

Errors are trappable: out of memory, bad handle, sprite limit, unsupported window format. `GUPDATE 0` plus
`SPRITE UPDATE` batches presentation; with automatic presentation `SPRITE UPDATE` presents the union rectangle itself.
Constants (`KSpriteMax`) would go in the root `ql32.inc`.

## 7. Effort and risk

| Item | Effort | Risk |
|---|---|---|
| Benchmark and demo switch to `BLIT` | 0.5 day plus board | low |
| Native sprites: window pixel read/write interface, sprite table, update, host fake and tests | 3-5 days | medium: overlap ordering, resize/mode changes, palette change |
| CYD memory and speed verification | 1 day, needs board | low |
| Tenstar and VGA adapters | 1-2 days each | medium for VGA packed formats |
| Docs, spec, `ql32.inc`, tests | 1 day | low |

Open questions for the user: sprite max size and count (proposed 64x64 / 16), whether collision helpers are wanted,
and whether palette changes should auto re-map sprites.

## BLIT vs filled-circle benchmark results

Measured on hardware (20 frames each, `TICKS()`, ms/frame including the
frame present). "circle" = two filled circles per ball plus ink erase, as in
`gt-s04-balls`; "blit+rect" = RECT erase plus `BLIT` of a pre-loaded
`LOADIMAGE` bitmap with colour-key transparency; "rect only" = erase only
(present/loop floor).

| Board | Size | Balls | circle | blit+rect | rect only |
|-------|------|-------|--------|-----------|-----------|
| CYD   | 13x13 | 8  | 38.2 | 59.8  | 18.0 |
| CYD   | 13x13 | 16 | 76.2 | 120.3 | 35.8 |
| CYD   | 24x24 | 8  | 39.7 | 83.5  | 18.0 |
| CYD   | 24x24 | 16 | 78.7 | 166.7 | 35.8 |
| Tenstar | 13x13 | 8  | 22.3 | n/a | 16.9 |
| Tenstar | 13x13 | 16 | 44.5 | n/a | 21.1 |
| Tenstar | 24x24 | 8  | 23.2 | n/a | 16.9 |
| Tenstar | 24x24 | 16 | 46.1 | n/a | 21.3 |

(Tenstar blit column was clipped off the 240px screen and not captured; the
CYD result is decisive.)

Findings:

- BLIT does not cache the image: `IndexedBitmap::readRow` reads every row
  from the open file via `readAt` into a freshly allocated `std::vector`,
  and maps palette entries to nearest colour per pixel on every blit.
  RAM cost is one file handle plus a transient per-row vector (heap free
  stayed ~126 KB after the runs), but CPU/storage cost scales with image area.
- On the CYD, BLIT is 1.6x (13x13) to 2.1x (24x24) slower than filled
  circles. Circle cost is nearly size-independent; BLIT cost grows with area.
- Decision: the Grand Tour balls scene stays on `CIRCLE`. Sprites should
  not be built on the current streaming BLIT; they need a RAM-cached,
  pre-mapped (native pixel format) bitmap path first.

## Raw BLIT results (CYD, 20 frames, ms/frame)

After raw index-copy BLIT with the 4 KB row cache (`IMAGEPALETTE` applied once):

| Size | Balls | Circle | BLIT+rect | Rect only | BLIT cost per ball |
|------|-------|--------|-----------|-----------|--------------------|
| 13x13 | 8 | 46.1 | 37.6 | 22.9 | 1.8 ms (was 5.2) |
| 13x13 | 16 | 91.4 | 74.6 | 44.9 | 1.9 ms |
| 24x24 | 8 | 47.6 | 39.8 | 22.9 | 2.1 ms |
| 24x24 | 16 | 93.3 | 78.3 | 44.5 | 2.1 ms |

Raw BLIT is about 2.9x cheaper than the old streamed nearest-colour BLIT and about 1.2-1.6x cheaper than filled circles including the erase rect. Absolute times differ from the #115 run (circle 38 ms then, 46 ms now) because of the debug bar and board state; compare columns within one run. Tenstar not re-benchmarked; golden 16/16 passes on both boards. The Grand Tour balls scene was left on circles (gain too small to justify risk).

## Circle vs raw BLIT, both boards (ms/frame, 20 frames, main after #119)

The Tenstar layout was scaled to its 240x135 screen (balls were clipped in the #115 run). "BLIT+rect" erases with a rect then blits; "rect only" is the floor. BLIT cost = (BLIT+rect - rect only) / balls.

| Board | Size | Balls | Circle | BLIT+rect | Rect only | BLIT / ball | Old BLIT+rect (#115) |
|-------|------|-------|--------|-----------|-----------|-------------|----------------------|
| CYD | 13x13 | 8 | 46.1 | 37.6 | 22.9 | 1.8 ms | 59.8 |
| CYD | 13x13 | 16 | 91.4 | 74.6 | 44.9 | 1.9 ms | 120.3 |
| CYD | 24x24 | 8 | 47.6 | 39.8 | 22.9 | 2.1 ms | - |
| CYD | 24x24 | 16 | 93.3 | 78.3 | 44.5 | 2.1 ms | - |
| Tenstar | 13x13 | 8 | 23.4 | 19.2 | 11.6 | 0.95 ms | not captured (clipped) |
| Tenstar | 13x13 | 16 | 46.8 | 38.0 | 22.8 | 0.95 ms | not captured |
| Tenstar | 24x24 | 8 | 24.5 | 21.7 | 11.6 | 1.3 ms | not captured |
| Tenstar | 24x24 | 16 | 48.7 | 41.7 | 22.8 | 1.2 ms | not captured |

Circle on the Tenstar matches #115 (22-23 / 44-46 ms). Raw BLIT is 10-20% faster than a filled circle on both boards once the erase rect is included (the rect dominates: roughly 55-60% of the BLIT+rect time). The CYD circle column is slower than in #115 (46 vs 38 ms at 13x13 x 8) (cause not investigated; board state and firmware differ between runs), so compare columns within a run. BLIT is worth using for multi-colour sprites and for key-skip, not as a large speed-up over small filled circles.
