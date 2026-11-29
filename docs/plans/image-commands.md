# Image and bitmap commands: roadmap

Status: phase 1 implemented (RAM images, GGRAB, GPIXEL, IMAGEPIXEL, SETPIXEL, SAVEIMAGE, masks, BLIT MASK; `BLIT MASK` takes the mask first, GGRAB/GPIXEL use window #1); phase 2 implemented (`BLITRECT`, trailing `FLIP n` on `BLIT`/`BLITRECT`, `CLONEIMAGE`, `SAVESCREEN`; `IMAGEFILL`/`IMAGERECT`, the `LOADIMAGE` key argument and the image palette set form are not part of it); phases 3-4 not started. Written against `origin/main` after #118 (`DEFAULTS`) and the raw-BLIT/palette
work (#116, #119). Costs are estimates unless stated. Builds on `docs/plans/sprites.md`, `docs/plans/blit-palette-model.md`
and `docs/plans/display-defaults.md`.

## 1. What exists today

| Item | Behaviour |
|---|---|
| `LOADIMAGE(path$)` | QIMG v2 file (4-bit indexed, 16 RGB palette, 64-byte header), max 2048 px per side and 1 MiB. Returns a session-owned handle. |
| `BLIT [MAP] [#win,] h, x, y [, key]` | Raw index copy, one optional colour-key source index, clipped to the window. `MAP` = nearest-colour compat form. Payload up to 4096 bytes is cached in RAM, larger images stream rows from storage. |
| `IMAGEPALETTE h[, first, count]`, `IMAGEPALETTE(h,i)`, `IMAGECOLORS(h)` | Load/read the image palette. The display palette is shared; the session that last changed it owns it and it is restored at program end. |
| `UNLOADIMAGE h` | Releases the handle. |
| `GCOPY` | Rectangle copy inside one window (ops copy/OR/XOR/AND-NOT), fast nibble paths. |
| `PLOT/LINE/RECT/CIRCLE/TEXT` | Draw to a window only. |
| `@SCREEN` (serial) | Debug capture of the whole display to the host (PPM), not a BASIC command. |

Missing: any image that is not a file (so no in-RAM image), pixel read-back, capture, saving, drawing into an image, image
size queries, partial/flipped/scaled blits.

## 2. Design principles

1. **One image object**, a handle in the existing per-session table. Today's file-backed images and new RAM images share
   the handle space and `BLIT`; `UNLOADIMAGE` frees either.
2. **4-bit indexed only** in the first phases (matches the 16-colour display model on CYD, Tenstar and VGA). 8-bit is
   deferred (section 6).
3. **Raw indices, own 16-entry palette.** A RAM image carries a palette like a file image, so `SAVEIMAGE` writes a valid
   QIMG v2 and `IMAGEPALETTE` works on it. Capture copies the display palette into the image.
4. **Session ownership.** Handles, RAM and limits are per session and are freed on session end, as today. No cross-task
   sharing in the first phases.
5. **Tiny code.** Commands are compact VM handlers behind the existing graphics service interface; no FabGL/LVGL types in
   portable interfaces. Fixed-point and no allocations beyond the pixel buffer.
6. **Failure is trappable.** Out of memory, bad handle, bad rectangle all raise normal catchable errors; nothing is
   silently clipped to nothing except the documented clipping.

## 3. Command catalogue

Priority: **M** must (phase 1-2), **S** should, **L** later.

### 3.1 Create, query, free

| Pri | Syntax | Semantics | Errors |
|---|---|---|---|
| M | `h = NEWIMAGE(w, h[, fill])` | Blank RAM image `w`x`h`, filled with index `fill` (default 0). Palette: copy of the current display palette. | Not found: none. Out of range (`w,h` < 1 or over limit), "not enough memory". |
| M | `UNLOADIMAGE h` | Existing; also frees RAM images. | bad handle |
| M | `IMAGEWIDTH(h)`, `IMAGEHEIGHT(h)` | Pixel size. | bad handle |
| S | `IMAGEKIND(h)` | 0 file-backed (streamed or cached), 1 RAM image. Rarely needed, but useful for `SAVEIMAGE` diagnostics and tests. | bad handle |
| S | `IMAGEPALETTE h, i, rgb` (a third form) | Set image palette entry `i` (RAM images only, file images are read-only). Complements the existing load-to-display form. | bad handle, read-only image |
| S | `CLONEIMAGE(h)` | Copy of an image into a new RAM image (so a file image can be edited). | memory |

### 3.2 Capture and save

| Pri | Syntax | Semantics | Errors |
|---|---|---|---|
| M | `h = GGRAB([#win,] x, y, w, h[, into])` | Copies a window rectangle into a RAM image (new handle, or into an existing RAM image `into` to avoid allocation per call, the sprite save-under case). Rectangle is clipped to the window; the image is the clipped size unless `into` is given, in which case it must be at least as big and the clipped part is copied at the top-left. The image palette is the display palette at capture time. | empty rectangle after clipping, memory, `into` too small |
| M | `SAVEIMAGE h, path$` | Writes a QIMG v2 file (header, palette, payload). Refuses to overwrite an existing file unless `FORCE` is given, same rule as `COPY`. Works on file and RAM images, on `FFS:` and `SDC:`, in chunks (no full-image RAM duplicate). | exists, device/path errors, storage full |
| S | `SAVESCREEN path$` | Shorthand for the visible window: `GGRAB` + `SAVEIMAGE` + free with no temporary handle. Useful for screenshots from BASIC. | as above |

Notes: `GGRAB` reads the window's 4-bit buffer, so it is a memcpy per row (about the cost of a `GCOPY`, 2 to 3 ms for a
320x60 strip on the CYD). Reading from a window that is not the current output uses the same window resolution rules as
`GCOPY`. Capture of the physical display (all windows composed) is not planned, only per-window.

### 3.3 Pixel access

| Pri | Syntax | Semantics | Errors |
|---|---|---|---|
| M | `GPIXEL([#win,] x, y)` | Colour index 0..15 of a window pixel, -1 outside the window. Pairs with `PLOT` and makes collision tests possible. | none (outside = -1) |
| M | `IMAGEPIXEL(h, x, y)` | Index of an image pixel, -1 outside. | bad handle |
| M | `SETPIXEL h, x, y, index` | Writes one pixel into a RAM image. | bad handle, read-only image |
| S | `IMAGEFILL h, index` / `IMAGERECT h, x, y, w, h, index` | Block fill of a RAM image without redirecting drawing. | as above |

### 3.4 Draw into an image: image-backed channels (no `DRAWTO`)

A global redirect (`DRAWTO`) is dropped: it is hidden state, resembles `LINETO`, and every drawing command would have to
know about it. QL/32 already has the right mechanism. Every graphics statement takes an optional `#channel`
(`PLOT #n`, `LINE #n`, `RECT #n`, `CIRCLE #n`, `TEXT #n`, `INK #n`, `PAPER #n`, `FONT #n`, `CLS #n`, `GCOPY #n`, `BLIT #n`, ...).
In the source, the VM resolves the channel and calls `graphics_->circle(session, channel, ...)` etc.; `WindowedService`
keeps one window per `(session, channel)` (`SurfaceKey` -> `WindowId`, created on demand by `ensureWindow`) with its own
ink, paper, OVER mode, text and graphics fonts, cursors and clip bounds. An image only needs to be a channel whose window
has no screen position and is never presented.

Syntax (proposal):

```
h% = NEWIMAGE(32, 32)          ' RAM image, handle as before
OPEN #5, IMAGE h%              ' channel #5 now draws into h%   (OPEN keeps its device-kind form)
INK #5, 3 : CIRCLE #5, 16, 16, 12, 1
TEXT #5, 2, 2, "QL"
CLOSE #5                       ' channel closed, image stays
BLIT h%, 40, 40 : SAVEIMAGE h%, "ball.qimg"
```

The device kind is added to the existing `OPEN` (`ChannelDevice` in `openTypedDevice`), so there is no new statement.
Channel numbers follow the existing rules.

| Aspect | Design |
|---|---|
| Binding | `OPEN #n, IMAGE h%` binds a window slot `(session, n)` to the image pixel buffer (4 bpp, the same `IndexedCanvas` format as windows). No copy: drawing writes the image's own memory. One open channel per image at a time (second open is "image already open"), several images may be open on different channels. |
| Window model | A *detached* window: bounds `0,0,w,h` in image coordinates, never composed to the screen, no `GUPDATE`/dirty-rect or presenter involvement, no mirrors, excluded from `MIRROR` sources and window-mode tiling. |
| Clipping | Everything clips to the image rectangle exactly as to a window (the same code path). |
| Palette | Drawing writes indices. The image's own 16-entry palette is the reference (`IMAGEPALETTE h%` reads it); `PALETTE` on an image channel edits the image palette, not the display. `INK #n, c` validates against 16. |
| State | Ink, paper, OVER, fonts (`FONT`/`GFONT` handles from `LOADFONT`) and cursors are per channel, defaults at open: ink 7, paper 0, OVER normal, built-in font. `DEFAULTS` resets them like any window of the session (display-wide parts untouched). |
| Text | `TEXT #n`, `PRINT #n` and `AT #n` work as for windows (the text path renders into the same canvas). |
| Ownership | Image and channel belong to the session. `CLOSE #n` or session end unbinds the channel; session end frees the image (existing path). `UNLOADIMAGE h%` while a channel is open: error "image is open on #n". The VM's `executionChannels_` closes channels at program end already. |
| Lifetime of draw state | None outside the channel; a stray open channel costs only its window slot (about 100 bytes of state), no global mode to get stuck in. |
| Images that cannot be channels | File-backed (read-only, streamed) images and masks: error "image is read-only". Use `CLONEIMAGE` first. |

Which commands work on it: all drawing and window-state statements (they already take `#n`): `PLOT LINE RECT CIRCLE TEXT PRINT AT CLS
INK PAPER OVER FONT GFONT GCOPY BLIT`. Not meaningful and rejected on image channels: `WINDOW` (size is the image), `CLOSEWINDOW`
(use `CLOSE`), `GUPDATE` (ignored, no presentation), `MIRROR` as destination. `BLIT #n, src, x, y [MASK m]` composes one image into another,
which is how sprites with background are baked offscreen.

Channel-aware capture and blit (this is the consistent rule):

- `GGRAB([#n,] x, y, w, h[, into])` grabs from window or image channel #n.
- `GPIXEL([#n,] x, y)` reads from #n (image reads without opening a channel stay `IMAGEPIXEL h%, x, y`).
- `BLIT [#n,] h, x, y` draws to window or image channel #n. `GGRAB` then `BLIT` with different channels moves pixels between
  screen and images with the same two commands, so no separate image-to-image copy command is needed.

Cost and effort: the drawing code is unchanged because it already works on an `IndexedCanvas` resolved by channel; the work is (a) a
`WindowManager` entry type that wraps an external pixel buffer instead of allocating from the canvas arena and is excluded from
composition, (b) `ensureWindow` for such keys, (c) the `OPEN ... IMAGE` device kind and `CLOSE` unbinding, (d) guards on window-only
statements. RAM: no pixel copy; per open channel one window record plus font/cursor state (about 100 to 150 bytes). Estimated
effort 1.5 days (down from 2 for the redirect), medium-low risk because no drawing path changes; the risk is the arena/ownership
change in `WindowManager` (an image buffer must never be freed by the arena, and the window must never outlive the image).
Hardware: not needed for correctness; a short timing check on the CYD (offscreen `CIRCLE`, `BLIT`) and `HEAP STATS` for leaks.

Priority: **tier 4** (phase 4), after the BASIC sprite library, as the user asked. Phases 1 to 3 do not depend on it
(`NEWIMAGE` + `SETPIXEL` + `GGRAB` + `BLIT MASK` cover sprites).

### 3.5 BLIT variants

`BLIT` keeps its form. New forms are additions, each a trailing option set so the common case stays small:

| Pri | Syntax | Semantics |
|---|---|---|
| M | `BLIT [#win,] h, x, y [, key]` | Existing. |
| S | `BLITRECT [#win,] h, sx, sy, sw, sh, dx, dy [, key]` | Draw part of an image (sprite sheets, tile maps, background restore of a sub-rectangle). Clipped on both sides. |
| S | `BLIT ... , FLIP n` | `n` = 1 horizontal, 2 vertical, 3 both. Rows reversed or nibble-reversed in the copy loop. |
| S | `LOADIMAGE(path$[, key])`, `BLIT ... , key` | The transparent colour key stays an optional argument (of `LOADIMAGE`, kept with the handle, and of `BLIT`, which overrides it); there is no separate `IMAGEKEY` command. A key stored with the handle is runtime-only: the QIMG v2 header is full (16-byte prefix + 48-byte palette = 64), so saving it in the file needs a v3 header (open question 3). Alternative name if a statement is preferred: `TRANSPARENT h%, c`. |
| L | `BLIT ... , SCALE n` | Integer 2x/3x zoom, nearest-neighbour only. |
| M | `BLIT [#win,] h, x, y MASK m` | Masked blit, see 3.7 (needed for sprites). |
| L | `BLIT ... , OP n` | Combine ops (OR, XOR, AND-NOT) as in `GCOPY`. |

### 3.6 Other

| Pri | Syntax | Semantics |
|---|---|---|
| L | `IMAGEROTATE`, `IMAGESCALE h, w, h` | Image-to-image transforms into a new RAM image; only if programs need them. |
| L | `LOADIMAGE` of other formats (BMP/PNG) | Done on the host with a converter tool (`tools/`) rather than on the device. Not on the device. |
| L | 8-bit images (`NEWIMAGE ... ,8`) | Only after a display mode with 256 colours exists. |


### 3.7 Masks (`BLIT ... MASK`)

Needed for sprites: a colour key makes one palette index unusable inside the sprite (a black outline cannot be index 0
if 0 is transparent). A mask separates "shape" from "colour".

| Option | RAM | Verdict |
|---|---|---|
| A. Colour key only (today) | 0 | Keep; sufficient for simple art, wastes one of 16 colours. |
| B. Separate 1-bit mask image | 1 bit/pixel (13x13 ball = 26 B, 32x32 = 128 B) | **Recommended.** Cheap, exact, any colour usable. |
| C. 4-bit alpha-ish (blend level per pixel) | 4 bits/pixel | Rejected: the display is 16 indexed colours, no truecolour blend; would need a blend table. |
| D. Mask derived from the key at each blit | 0 | That is option A. |

Mask object: a mask is an ordinary RAM image created in 1-bit format (`NEWMASK(w,h)`, kind 2, 8 pixels per byte, row stride
`(w+7)/8`). Sharing the handle table keeps `UNLOADIMAGE`, size queries and ownership uniform. A mask must be at least as
big as the drawn region; a larger mask is allowed (extra ignored).

Creation:

| Source | Syntax | Notes |
|---|---|---|
| From colour key | `m = MASKFROM(h, key)` | 1 where the pixel index is not `key`. The usual way: draw the sprite on a key colour, derive the mask once. |
| From a grabbed region | `h = GGRAB(...)` then `m = MASKFROM(h, key)` | A grabbed region is an image, so no special form. |
| From a file | `m = LOADMASK(path$)` | Reads a QIMG v2 file and thresholds it (index 0 = 0, others = 1), so masks are authored as ordinary 4-bit images. No new file format. |
| Manual | `SETPIXEL m, x, y, 0/1` | Same command as for images, value 0/1. |
| Save | `SAVEIMAGE m, path$` | Writes a 4-bit QIMG (0/1 indices, black/white palette) that round-trips through `LOADMASK`. |

Semantics of `BLIT [#win,] h, x, y MASK m [, key]`: a source pixel is written only where the mask bit is 1 (and, if a key
is also given, where the index differs from the key). Clipped like `BLIT`. Error if `m` is not a mask or is smaller than the
image. The inner loop reads one mask byte per 8 pixels (estimate: about 20% slower than key-only; for a 13x13 sprite far below
1 ms on the CYD).

Background save/restore for sprites: restore needs no mask (it copies a rectangular grab back with a plain `BLIT`/`BLITRECT`);
only the sprite draw uses `MASK`. `FLIP` applies to the mask like the image. RAM per sprite on the CYD = image (4 bpp) + mask
(1 bpp) + save-under (4 bpp): a 32x32 sprite costs 512 + 128 + 512 = about 1.2 KB, so 8 such sprites fit well inside the
24 KB budget. Masks count against the same budget.

Priority: **must** (phase 1), because key-only sprites cannot have a fully coloured outline.

### 3.8 Naming summary

New functions: `NEWIMAGE, NEWMASK, GGRAB, GPIXEL, IMAGEPIXEL, IMAGEWIDTH, IMAGEHEIGHT, MASKFROM, LOADMASK, CLONEIMAGE`.
New statements: `SAVEIMAGE, SETPIXEL, BLITRECT, IMAGEFILL, IMAGERECT, SAVESCREEN`. New `OPEN` device kind: `IMAGE h%` (see 3.4). New `BLIT` options: `MASK m`,
`FLIP n`. All are reserved names, registered together with the usual clear error.


## 4. Memory, limits and ownership

CYD has no PSRAM: about 100 KB heap free with music and the spill budgets (see `docs/plans/sprites.md`), so RAM images are
bounded by a per-session budget:

| Board | Per-image max | Per-session budget | Notes |
|---|---|---|---|
| CYD (no PSRAM) | 16 KB payload (about 180x180) | 24 KB total | Largest free block is about 5 KB when music and a big canvas are active (known fragmentation, gap #17): a 4 KB image is safe, 16 KB may fail. Failure is a trappable "not enough memory", never a crash. |
| Tenstar (PSRAM) | 256 KB | 512 KB | Allocate from PSRAM (`MALLOC_CAP_SPIRAM`) behind the same allocation function. |
| Olimex / LilyGO VGA (no PSRAM) | 8 KB | 16 KB | Frame buffer already uses most of the heap. |
| Host | 1 MiB (as today) | 8 MiB | Tests. |

Cost per image: 4 bits per pixel, plus 48 bytes palette and about 24 bytes bookkeeping. A 13x13 ball is 91 bytes
payload. Limits come from one constant table per profile, checked in one function, reported in `SYSINFO$` and
`CAPABILITY("image.ram")` (1 where RAM images exist, else 0).

Allocation rules: one `malloc` per image, never reallocated; `GGRAB ... into` and image channels exist so programs can reuse
buffers instead of allocating each frame (an allocation in a hot loop is both slow and a fragmentation risk on the CYD).
All handles are session-owned and freed when the session ends (existing path). A task started with `TASK` has its own
budget and handles; passing an image to a task is by `SAVEIMAGE`/`LOADIMAGE`, no sharing.

## 5. Interactions

- **Palette ownership (#119).** Images never change the display palette except `IMAGEPALETTE h` (existing, which makes the
  caller the palette owner). `NEWIMAGE` and `GGRAB` read the display palette but do not own it. `BLIT` of a RAM image is
  raw like any other, so a grabbed image restores correctly only while the display palette is unchanged; to restore under
  a changed palette, save the palette first (`IMAGEPALETTE(h,i)` can read back each entry).
- **`DEFAULTS` (#118).** `DEFAULTS` does not touch images or the image budget. `DEFAULTS ALL`/`LOAD` change the display
  palette under images, same as any `PALETTE`; documented. `DEFAULTS` resets the per-channel state of image channels like any
  window of the session (ink, paper, fonts).
- **`GUPDATE 0` / dirty rects (#110).** `GGRAB` and `GPIXEL` read the window buffer, so they see unpresented drawing and
  need no present. `BLIT`/`BLITRECT` mark only their destination rectangle dirty. Drawing into an image channel (`OPEN #n, IMAGE h%`) marks
  nothing dirty.
- **Task windows and canvases.** Capture and blit work on any window the session owns, including a task window,
  using the same resolution as `GCOPY`. Mirrors forward `BLIT` unchanged and ignore image channels.
- **QIMG format.** `SAVEIMAGE` writes v2 unchanged. The header is full (prefix + palette = 64 bytes), so a key held by the handle is not saved; the program re-sets it after `LOADIMAGE`.
- **Sprites.** `docs/plans/sprites.md` option "native" or "library" is made much simpler: save-under = `GGRAB ... into`,
  restore = `BLIT`/`BLITRECT`, so a sprite library in BASIC `INCLUDE` becomes feasible with phase 1-2 only (about 60
  lines), and a native sprite manager can wait for measurement.
- **Boards.** VGA boards have 3 bits per pixel in the display, so `GGRAB` reads the 4-bit logical index (the window model
  is 4-bit on all boards, see `GDEPTH`) and is allowed everywhere. The `CAPABILITY("image.ram")` check lets programs
  degrade where the budget is zero.

## 6. 4-bit vs 8-bit

Everything above is 4-bit with a 16-entry palette. Adding 8-bit means a display mode with 256 colours and a second pixel
format in every command; there is no hardware that needs it today (CYD/Tenstar present 16 palette entries into RGB565). It is
deferred. The API leaves room: `NEWIMAGE(w,h,fill[,bits])` with `bits` = 4 only for now, and QIMG header format `4`
identifies depth, so format `8` is available.

## 7. Implementation plan (phased)

Common to every phase: one PR per phase from `origin/main`; host and sanitized ctest, all pio builds
(esp32_2432s028_spiffs, olimex_esp32_sbc_fabgl, ql32_tenstar_esp32s3), golden 16/16 where the VM changes, language
reference + spec + CHANGELOG, `git status` check for untracked files, wait for CI, then merge. Names and arity are registered
in `src/language/interpreter.cpp` (`builtinCommands`, function arity table, `resolveCalls`, parser branches); handlers live in
`src/vm/interpreter.cpp` next to `LOADIMAGE`/`UNLOADIMAGE`; pixel access goes through new virtuals in
`include/ql32/graphics/service.hpp`, implemented in `windowed_service.{hpp,cpp}` and `bitmap.{hpp,cpp}` (RAM image type).

### Phase 1: RAM images, GGRAB, SAVEIMAGE, BLIT MASK (the "GGRAB update")

Scope: RAM image type and budget; `NEWIMAGE`, `NEWMASK`, `IMAGEWIDTH/HEIGHT`, `GPIXEL`, `IMAGEPIXEL`, `SETPIXEL`, `GGRAB`
(with `into`), `SAVEIMAGE` (+`FORCE`), `MASKFROM`, `LOADMASK`, `BLIT ... MASK`, `CAPABILITY("image.ram")`, `UNLOADIMAGE` of
RAM images, a budget line in `SYSINFO$`.

| Area | Files |
|---|---|
| RAM image/mask type, budget, allocation (PSRAM on Tenstar) | `include/ql32/graphics/bitmap.hpp`, `src/graphics/bitmap.cpp` |
| Window read-back, masked blit, handle-aware blit | `include/ql32/graphics/service.hpp`, `windowed_service.hpp`, `src/graphics/windowed_service.cpp` |
| Parser, arity, reserved names, `BLIT ... MASK` option | `src/language/interpreter.cpp` |
| Handlers, handle table (kinds: file, RAM, mask), free at session end, chunked `SAVEIMAGE` writer + `FORCE` rule | `src/vm/interpreter.cpp` |
| Per-profile limits (one constant table) | `src/platform/*/main.cpp` or a profile header |
| Docs | language reference, `QL32-LANG-001.md`, CHANGELOG, status line of this plan |

Host tests (`tests/graphics_tests.cpp` plus a language test): `GGRAB` clipped, empty and `into` too small; `GGRAB` sees
unpresented `GUPDATE 0` drawing; palette copied; `SAVEIMAGE` then `LOADIMAGE` round trip (payload and palette identical);
refuse-overwrite and `FORCE`; storage-full and bad-device trappable errors; `NEWIMAGE` limits and budget exhaustion;
`SETPIXEL`/`IMAGEPIXEL`/`GPIXEL` bounds (-1 outside); `MASKFROM` correctness; `BLIT MASK` with a larger mask, mask plus key,
clipping at all four window edges, odd widths; wrong handle kinds (mask as image, image as mask); handles freed at session end
and by `UNLOADIMAGE` (no leak under ASan).

Hardware gate (CYD; ask the coordinator for the port first; debug bar ON, no FORMAT): `GGRAB` 320x60 strip timing;
`SAVEIMAGE` to FFS: and SDC: then `LOADIMAGE` back (`@SCREEN` compare); an outlined masked sprite over a patterned background
using a `GGRAB`/restore loop; `HEAP STATS` before and after 8 sprites (ilargest must not collapse); budget-exceeded message at
the limit. Tenstar: same smoke test if the port is free, otherwise build-only, stated plainly.

Effort: about 2.5 days (read-back and masked blit 0.5, RAM type/budget/handles 0.5, `GGRAB`/`SAVEIMAGE` 0.5, parser and docs
0.5, tests and hardware 0.5). Risks: the handle table assumes file readers (add a small kind enum); CYD fragmentation (one
malloc per image, budgets, `into` reuse); the `SAVEIMAGE` write path on both storage back-ends (chunk size and `FORCE`
semantics must match `COPY`); mask bit-order bugs (odd-width tests).

### Phase 2: blit forms and image editing

`BLITRECT`, `FLIP`, optional key argument of `LOADIMAGE`, image palette set form, `IMAGEFILL/IMAGERECT`, `CLONEIMAGE`, `SAVESCREEN`. Files: as phase 1
without the budget code. Tests: sub-rectangle clipping, flip on odd widths and with a mask, `CLONEIMAGE` independence,
`SAVESCREEN` round trip. Hardware: quick visual check and `BLITRECT` timing. Effort 1.5 days, low risk.

### Phase 3: sprite library in BASIC

`examples/lib/sprite.inc` (INCLUDE) using `GGRAB ... into` for save-under and `BLIT MASK` for drawing, restoring in reverse
order for overlap, with a dirty-rect friendly `GUPDATE`. The Grand Tour balls are converted and measured against the circle
version on the CYD; the result decides whether a native manager is needed. Files: `examples/`, docs. Tests: a host program
that moves two overlapping sprites and compares the window to the expected picture. Hardware: timing and heap on the CYD.
Effort 1.5 days; risk is BASIC loop speed (measured; native manager is the fallback).

### Phase 4: image-backed channels (`OPEN #n, IMAGE h%`)

Design in 3.4: a detached window wrapping the image buffer, bound by a new `OPEN` device kind; channel-aware `GGRAB`/`BLIT`/`GPIXEL`.
Files: `window_manager.*` (external-buffer window, excluded from composition), `windowed_service.*` (`ensureWindow`), `src/vm/interpreter.cpp`
(`OPEN ... IMAGE`, `CLOSE`, guards on `WINDOW`/`CLOSEWINDOW`/`GUPDATE`), `src/runtime` channel device kinds. Tests: the existing
drawing tests re-run against an image channel, `GGRAB`/`BLIT` between window and image, unload-while-open error, session-end cleanup
under ASan. Effort 1.5 days, medium-low risk; start only when phase 3 shows demand.

### Phase 5 (only if measured necessary)

Native sprite manager, `SCALE`, `OP`, transforms, 8-bit images. Separate design.

Totals: the GGRAB update (phase 1) about 2.5 days; phases 1 to 3 about 5.5 days. Sprites stay last.

## 8. Risks

- Fragmentation on the CYD (gap #17): large images may fail even when total heap is sufficient. Mitigation: budgets,
  reuse via `into`, trappable errors, and measured limits from phase 1-2 hardware checks.
- Image channels: the buffer is owned by the image, not the window arena, so lifetime and free order must be enforced (image
  cannot be unloaded while open; session cleanup closes channels before freeing images). Do it last.
- `SAVEIMAGE` is a file write: it must follow the shell safety rules (no overwrite without `FORCE`, trappable errors)
  and write in chunks on the device.
- Reserved-name collisions with common variables (`GRAB`): all new names are listed as reserved in one
  place with the usual clear error.

## 9. Open questions for the user

1. Is a per-session RAM budget of 24 KB on the CYD acceptable, or should images be allowed to take more at the cost of
   other features (music, canvases)?
2. `GGRAB` name: keep `GGRAB`, or a longer `GRABIMAGE` for consistency with `LOADIMAGE`/`SAVEIMAGE`? (Plan uses `GGRAB`.)
3. Transparent key: keep it only as an optional argument of `LOADIMAGE`/`BLIT` (proposed), or also save it with the file (needs a QIMG v3 header; alternative statement name `TRANSPARENT h%, c`)?
4. Image-backed channels (`OPEN #n, IMAGE h%`, 1.5 days): keep as tier 4 after the BASIC sprite library, or earlier? Is `OPEN #n, IMAGE h%` the right spelling?
5. Overwrite rule for `SAVEIMAGE`: the same refuse-unless-`FORCE` as `COPY`, or always overwrite for screenshots?
6. Do you want `SAVESCREEN` to capture only the current window, or the composed physical display (all tasks' windows)?
7. Mask format: is the separate 1-bit mask (`NEWMASK`, `MASKFROM`, `LOADMASK`) what you want?
8. Are 8-bit images needed for any planned hardware, or do we keep 4-bit only?
