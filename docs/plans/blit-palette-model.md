# BLIT palette model: no-conversion blit with isolated palette commands

Status: implemented (raw BLIT, BLIT MAP, IMAGEPALETTE/IMAGECOLORS, small-image row cache, palette restore at program end). Written against `origin/main`. Speed figures are
estimates from reading the code (not measured) unless stated.

## 1. Proposal

`BLIT` stops mapping colours. Showing an image in its own colours becomes three isolated steps:

1. read the image palette (new, isolated),
2. set the display palette (existing `PALETTE`),
3. `BLIT` as a raw index copy with the colour-key skip.

## 2. Current behaviour (verified in source)

`BLIT` (`src/vm/interpreter.cpp` ~3030-3090), `IndexedBitmap` (`src/graphics/bitmap.cpp`), `drawIndexedRow` (`src/graphics/windowed_service.cpp`):

- Every `BLIT` builds a 16-entry map: for each of 16 source colours it scans all display palette entries calling `paletteColor()` (16 x N calls), picks the nearest RGB by squared distance.
- Rows are read from the file twice: a validation pass over all rows, then the draw pass. Each `readRow` allocates a temporary vector and unpacks nibbles to bytes through `storage->readAt`.
- Each row is mapped byte by byte, then `drawIndexedRow` calls `setPixel` per pixel and presents one region per row.
- Nothing is cached per handle except the header and palette, so each `BLIT` costs 2 x height storage reads. A 13x13 ball is about 26 file reads per draw; this, rather than colour mapping, probably dominates and explains the "not clearly faster than CIRCLE" estimate in `docs/plans/sprites.md`.
- The colour key is a source-palette index applied before mapping; the key skips pixels, so it also acts as a raw index test.
- Nearest-colour mapping silently produces wrong colours when the display palette lacks the image colours (the default 16-colour palette is not the image palette), and two image colours can collapse to one display colour.

Existing palette facilities: `PALETTE start,rgb[,rgb...]`, `PALROT`, `PALSHIFT`, `PALFADE`, `GPALETTE$(i)`, `GPALETTESIZE()`. Spec section on `PALETTE`: the palette is **display-wide and shared** (not per window); retained pixels in every window use the new mapping. Display formats: 16 entries (4-bit) on CYD, Tenstar and the retro/PSRAM-DMA VGA profiles. 8-bit windows and 8-bit QIMG are not supported today (QIMG v2 format 4 only).

## 3. The proposed model: assessment

Good: palette handling becomes explicit and predictable; it matches how retro hardware works (images carry a palette, you load it); `BLIT` becomes cheap and loses its surprising per-blit cost; palette effects (`PALFADE`, `PALROT`) apply to blitted images, which nearest-mapping cannot do after the fact.

Costs and constraints:

1. **Shared palette.** One display palette is shared by all windows, tasks and canvases. Loading an image palette recolours everything else on screen (the director, tiles, text). With nearest mapping, several images and the UI coexist; with raw indices they must share one palette. Programs with two images that have different palettes will show one wrongly. Mitigations: a convention (reserve indices 0-1 or 0-7 for UI, images use the rest; `PALETTE` range form already supports partial loads), or authoring tools that quantise all assets to one shared palette.
2. **Ownership and restore.** Today palette changes persist after a program ends; a task that sets the palette changes the whole display. This is the same class of problem as the `GUPDATE` ownership fix (#114). Recommend: a palette change made by a session is recorded and restored to the boot palette when the owning session ends (supervisor/shell keeps the default); alternatively document "last writer wins" for v1. Needs a decision from the user.
3. **Fewer than 16 colours** are fine (unused entries are ignored). **More than 16** (8-bit) are not representable until an 8-bit QIMG/window exists; out of scope.
4. **Raw semantics.** If the image palette differs from the display palette, indices are displayed with display colours (wrong colours but no error). This must be documented prominently and a helper can make correct use easy (see API).
5. **Colour key** stays a source-image index compared against raw indices (unchanged meaning), which is now identical to a display index. No change.

## 4. API sketch

```basic
n% = IMAGECOLORS(h%)                 ' palette entries in the image (16 for QIMG v2)
c  = IMAGEPALETTE(h%, i)             ' packed 0xRRGGBB of image colour i (like RGB()/PALETTE)
IMAGEPALETTE h%                      ' statement: set display palette 0..n-1 from the image (isolated, convenience)
IMAGEPALETTE h%, first, count        ' partial load, e.g. keep UI colours 0..7
PALETTE i, IMAGEPALETTE(h%, i)       ' the primitive composition, always available
BLIT [#w,] h%, x, y [, key]          ' raw index copy, no mapping
BLIT MAP [#w,] h%, x, y [, key]      ' optional: the old nearest-colour behaviour (compat)
CAPABILITY("image.rawblit")          ' 1 when BLIT is raw (lets library code adapt)
```

`IMAGEPALETTE(h%, i)` returns the same packed value `PALETTE` accepts, so the user's step 1 and 2 are two isolated, composable pieces; the statement form is only sugar. `ql32.inc` gains `KImageColors = 16` if useful.

## 5. Breaking changes and migration

Existing users of `BLIT`: `examples/graphics/qimg-color-test.bas` (blits with the default palette, relies on mapping). The Grand Tour and the dirplayer do not call `BLIT` today (balls use `CIRCLE`; dirplayer uses text/rect), so the practical break is one example plus any user programs.

Options:
- **A (recommended): switch `BLIT` to raw, keep `BLIT MAP` for the old behaviour.** One-line migration (`BLIT` to `BLIT MAP`) or add `IMAGEPALETTE h%` before it. Changelog entry and a spec note; no flag needed. QL/32 is pre-1.0.
- B: new statement `BLITRAW` and leave `BLIT` alone. No break, but the good name keeps the slow behaviour; confusing long term.
- C: a mode switch `OPTION BLIT RAW`. More state, more tests; not worth it.

## 6. Performance and RAM

Expected gain is from removing work, not only mapping:

| Cost | Now | After (raw + cached rows) |
|---|---|---|
| Map build | 16 x N `paletteColor` calls per blit | none |
| File reads | 2 x rows per blit | none for a cached image (see below), else 1 x rows |
| Per-pixel | read, map, `setPixel` | nibble copy with key test into the canvas |
| Present | one region per row | one region for the whole image |

Caching the pixels on `LOADIMAGE` costs w*h/2 bytes (4-bit packed): 13x13 about 90 B, 64x64 2 KB, 320x180 full-screen 28.8 KB (too big for the CYD; keep streamed for images above a threshold, for example 4 KB). A 4-bit window copy with key skip can run at roughly `GCOPY` speed (about 1.9-2.7 ms for a 320x60 strip, measured), so a small sprite blit should fall to well under 1 ms (estimate, needs measurement) versus an estimated several ms today for 26 file reads. Whether file reads dominate should be confirmed with a TICKS benchmark on the board (ask for the port; this note touched no ports).

## 7. Effect on the sprite plan (#112)

It removes the hardest sprite problem: the saved background and the sprite image are both raw display indices, so restore and draw are plain copies with no palette conversion, and `docs/plans/sprites.md` section "Palette (4-bit)" simplifies (no define-time conversion, no stale-cache problem when `PALETTE` changes: palette changes recolour sprites automatically, as on real hardware). Sprites then share the one-palette constraint (item 3.1). The estimate of the sprite plan's effort goes down by about half a day. The cached-row `LOADIMAGE` below is a prerequisite shared with sprites.

## 8. Recommendation

1. Adopt the model: raw `BLIT`, `IMAGEPALETTE(h%,i)` function plus statement form, `BLIT MAP` kept as the compatibility path, `CAPABILITY("image.rawblit")`.
2. Cache pixels of small images at `LOADIMAGE` (threshold about 4 KB), validate once, present once per blit.
3. Decide palette ownership (restore at session end vs last writer wins) together with the shared-palette convention; document the convention for UI colours and add it to the showcase README.
4. Update the spec (`LOADIMAGE/BLIT` section, palette section), the language reference, `qimg-color-test.bas`, and add host tests: raw copy, key skip, partial `IMAGEPALETTE`, `BLIT MAP` equivalence with today's output, fewer-than-16-colour image.

## 9. Effort and risk

| Item | Effort | Risk |
|---|---|---|
| Raw `BLIT`, `BLIT MAP`, `IMAGEPALETTE`, `IMAGECOLORS`, tests, docs | 1-1.5 days | low-medium: behaviour break, mitigated by `BLIT MAP` |
| Row cache, single validate and present | 0.5 day | low; watch heap on the CYD (threshold) |
| Palette ownership/restore on session end | 0.5-1 day | medium: interacts with tasks, supervisor, `PALFADE`; decide first |
| CYD measurement | 0.5 day, needs the board | low |
| Tenstar and VGA | build only: shared graphics core | low; VGA 16-entry RGB222 palettes round the RGB values, so `IMAGEPALETTE` colours may differ slightly from `GPALETTE$` readback |

Risks: shared palette surprises (item 3.1); programs that relied on mapping show wrong colours until migrated; the 8-bit image question is deferred.

Open questions for the user: restore the palette when a program/task ends or leave last-writer-wins; keep `BLIT MAP`; threshold for cached images.
