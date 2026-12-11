# Changelog

## Unreleased

- Fixed: debugger `STEP`/`NEXT` only marked the target runnable, so an immediately following `WHERE` or `DEBUG CONTINUE` could run before the target re-paused and fail with `debug task is not paused` (seen as the Tenstar memory-test debugger-case failure after the debug bar PR changed timing). The scheduler now runs the stepped task on the next tick. Regression test in `tests/debugger_tests.cpp`; analysis in `docs/test-results/tenstar-main-retest-2-2026-11-30.md` is unchanged (hardware not retested).
- Docs/tests: clarified that `FONT`/`GFONT` need `handle,style` and `GETFONT` needs `selector,handle` (so `FONT 5` and `GETFONT(KFontTiny)` are argument-count errors, not a `KFontTiny` bug); added a regression test.
- Fixed: `DEBUGBAR ON` raised `expected expression` when used as a program statement (`ON` tokenizes as a keyword); it is now accepted like `DEBUGBAR OFF`. The REPL form was unaffected.
- Added the built-in 4×8 Atari-small font as `KFontTiny` (handle 5). Handles returned by `LOADFONT` now start at 6.
- Added a user-defined debug bar (QL/32-specific): `DEBUGBAR "%free %max %task/%tasks %uptime"` (supervisor shell). Keywords: `%free %max %blocks %min %task %tasks %uptime %clock %cpuload %diskaccess %music %late`; `%music` shows `MUS:n`, the number of the task owning the music stream; `%task` is the focused task number (follows alt-tab), `%cpuload` is the scheduler busy percentage. `DEBUGBAR DEFAULT` restores the standard layout. The layout is built by one portable formatter shared by all boards.

- Fixed: array views no longer enlarge every operand-stack entry and frame (this starved the Olimex heap and broke the Grand Tour music task); `StackEntry` is 40 B and `RuntimeFrame` 296 B again. Report: `docs/test-results/olimex-grand-tour-benchmarks-2026-11-30.md`.
- Tests: added the `cli_array_views` golden (host and Olimex) and an Olimex smoke-test report for array views and the global lookup cache (`docs/test-results/olimex-views-cache-2026-11-30.md`).

- Added one-dimensional array views (QL/32-specific, ADR-016): `proc a%(2 TO 5)` passes an aliased window of an array to a procedure or function; views can be forwarded and narrowed.
- VM: cached global-variable lookup by interned name (internal, ADR-015); about 15% faster global-heavy loops, no behaviour change.
- Tests: added the `cli_exec_statements` golden (host and Olimex) and an Olimex smoke-test report for `EXEC` and task messaging (`docs/test-results/olimex-exec-messaging-2026-11-30.md`).
- Added task messaging (QL/32-specific, ADR-014): `MSGSEND id, text$`, `MSGRECV$()`, `MSGCOUNT()` and `MYTASK()`. Each task has a bounded non-blocking mailbox (16 messages of up to 255 characters).
- Added restricted `EXEC statement$` (QL/32-specific, ADR-013): runs assignments, `PRINT` and command/procedure calls from a string (max 255 characters, no nesting, no control flow). Globals and the caller's locals are visible.
- `INCLUDE` expands each file once per module (QL/32-specific, ADR-012): repeated or diamond includes no longer fail with duplicate definitions.
- Tests: added the `cli_roadmap_features` golden (host and Olimex) and an Olimex test report for the roadmap changes (`docs/test-results/olimex-roadmap-2026-11-30.md`).
- VM: `%` arrays are stored as Int32 (4 bytes per element instead of 8); no behaviour change (ADR-011).
- VM: numeric fast paths for arithmetic, comparison, load and store, and cheaper FOR cleanup; a further ~16-19% faster loops and calls, no behaviour change.
- VM: fewer copies per instruction (single fetch, move-based pop, single-lookup store, reused call-argument scratch); about 10–15% faster, no behaviour change.
- VM: call frames store locals in a flat vector instead of a hash map (internal, ADR-010); about 16% faster procedure calls.
- Added a `procedure calls` VM benchmark and a recorded VM baseline (`docs/notes/vm-baseline.md`) ahead of slot-indexed locals and typed arrays.
- Added invocation-local arrays (QL/32-specific, ADR-009): `LOCal samples(31), m%(3, 3)`. Bounds are runtime expressions, storage is released on return and on trapped-error unwinding, and local arrays can be passed to other procedures.
- Added `&` string concatenation (QL/32-specific, ADR-008): `a$ & b$`, additive precedence, strings only; `+` still concatenates. `&H`/`&B` are literals only when all following characters are valid digits, so `a$&b$` works.
- Added writable string slices (QL/32-specific, ADR-007): `a$(1 TO 5) = "Super"`, `a$(7 TO) = x$`, `a$() = x$`. The replacement may change the string length; `a$(n) = x$` is still an array element.
- Added `REF` scalar parameters (QL/32-specific, ADR-006): `DEFine PROCedure swap(REF a, REF b)`. Value-result semantics; the caller must pass a plain scalar variable.
- Added default (optional) procedure/function parameters (QL/32-specific, ADR-005): `DEFine PROCedure box(x, y, col% = 7, label$ = "")`. Defaults are literals (number, optional `-`, or string matching the `$` suffix), must be trailing, and are applied by a prologue when the caller omits them. Not related to SMSQ/E `PARSTAT`.
- `AND` and `OR` now short-circuit (QL/32-specific, ADR-004): the right operand is not evaluated or type-checked when the left operand decides the result, so `IF x <> 0 AND 100 / x > 5` is safe. Results are still `1`/`0`; `XOR` still evaluates both operands. Programs relying on side effects in a skipped right operand must call it separately.
- Added `DEFAULTS WINDOW` / `DEFAULTS FACTORY WINDOW` (QL/32-specific): restores the calling session's window positions and sizes (`#0` console strip, `#1`, ...) to the defaults for the current display mode; plain `DEFAULTS` still leaves geometry alone. Not combinable with `ALL`; out-of-memory is a trappable error.
- Added `LIST FORMAT [n]` (QL/32-specific): per-session pretty printing of on-screen `LIST` output. 0 raw (default), 1 indent blocks, 2 colour tokens, 3 both. Stored source, files, `SAVE` and `EDIT` are unchanged; `DEFAULTS` resets it. `ql32.inc` names the values `KListRaw`, `KListIndent`, `KListColour`, `KListBoth`.

## v0.1.2 - 2026-11-29

- `TRAP` now catches invalid-argument/out-of-range errors from the graphics and image registries (for example `BLIT`/`BLITRECT` with a freed or unknown image handle), which previously aborted the program even under `TRAP`.
- Added image phase 2: `BLITRECT` (clipped source sub-rectangle), a trailing `FLIP n` option for `BLIT`/`BLITRECT` (1 horizontal, 2 vertical, 3 both, mask mirrored too), `CLONEIMAGE(h)` (editable RAM copy of a file image, RAM image or mask) and `SAVESCREEN path$ [FORCE]` (streams window #1 to a QIMG file with no image RAM).

## v0.1.1 - 2026-11-29

- Faster graphics statements, part 2: `INK`/`PAPER` validate against a cheap palette-size query instead of a full window-info build, and drawing statements reuse their argument and target vectors instead of allocating per call. CYD us/statement: INK 392 -> 112, PLOT 502 -> 242, RECT 750 -> 505, BLIT 13x13 980 -> 637; Tenstar: INK 312 -> 52, PLOT 405 -> 160, RECT 13x13 352 -> 243, BLIT 13x13 460 -> 320.
- Added RAM images and masks (image-commands plan phase 1): `NEWIMAGE`, `GGRAB` (screen rectangle to a RAM image, also into an existing one), `GPIXEL`, `IMAGEPIXEL`, `SETPIXEL`, `IMAGEWIDTH/HEIGHT`, `SAVEIMAGE ... [FORCE]`, `NEWMASK`, `MASKFROM`, `LOADMASK`, `BLIT MASK m,image,x,y` and `CAPABILITY("image.ram")`. Per-session RAM budget: 24 KB on the CYD, 512 KB on Tenstar. 8-bit images and image channels are not part of this phase.
- Faster graphics statements: `INK`, `OVER`, `PLOT`, `RECT`, `BLIT` and the other drawing commands skip the long builtin-name comparison chain in the VM. On the CYD, `RECT` drops from about 1.20 ms to 0.75 ms, `BLIT` 13x13 from 1.40 to 0.98 ms, `INK` from 0.73 to 0.40 ms per statement. The rect cost is independent of its size (1x1 to 100x100); the rest was fixed per-statement overhead.
- Fixed the boot-time `ql32.cfg` palette being undone when the startup program ended: `DEFAULTS ALL`/`LOAD` now make the palette the baseline, so the BLIT palette restore at program end does not revert it.
- Added `DEFAULTS` (display/console factory reset): `DEFAULTS [FACTORY] [ALL]`, `DEFAULTS SAVE`, `DEFAULTS LOAD`, with user defaults in `FFS:ql32.cfg`/`SDC:ql32.cfg` (ink, paper, palette, brightness), applied at boot on CYD and Tenstar; see the language specification.
- **BREAKING:** `BLIT` now copies image indices unchanged (raw) instead of mapping colours to the nearest display colour; use `IMAGEPALETTE image%` first to show an image in its own colours, or `BLIT MAP` for the old behaviour. Added `IMAGEPALETTE image%[,first,count]`, `IMAGEPALETTE(image%,i)`, `IMAGECOLORS(image%)` and `CAPABILITY("image.rawblit")`. Images up to 4 KB of pixels are cached in RAM at `LOADIMAGE` and blit with one present. The display palette is restored when the program that changed it ends.
- Fixed a task's `GUPDATE 0` / `GUPDATE SKIP` being silently undone when another session (for example the program that launched it) called `GUPDATE` or exited: the update state now belongs to the session that set it. A parallax task under the Grand Tour director no longer slows from about 48 to about 94 ms/frame when the director stops.
- CYD: ILI9341 SPI write clock raised from 40 to 80 MHz; full-stage present in the Grand Tour parallax scene drops from about 39 ms to about 30 ms (55 -> 46 ms per frame). Stable over a full Grand Tour and golden 16/16. Tenstar is unaffected (separate display driver).
- `GUPDATE` after `GUPDATE 0` now presents only the union of the regions changed since updates were switched off (no change: no present), instead of the whole screen; a small-change frame on the CYD drops from about 55 ms to 3 ms. `GCOPY` odd-pixel shifts in 4-bit windows use a nibble-shift path (14.6 ms -> 2.7 ms per 320x60 strip on the CYD).
- Grand Tour phase 6: ranked language-gap summary, phase 3-6 test results (CYD and Tenstar full tours, golden 16/16 on both).
- `GCOPY` within one row (horizontal scrolling) is up to 7.6x faster in 4-bit windows when the pixel shift is even (byte-aligned `memmove`); the Grand Tour parallax scene uses even shifts.
- Grand Tour phase 5: language-features scene (EVAL plotter, recursion, TRAP/RAISE, string SELect, DATA/READ pixel art).
- Grand Tour phase 4: sound scene (BEEP waveforms plus bundled VTX song with visualiser) and real file-command scene in the director; FILETYPE constants added to the Tenstar `ql32.inc`.
- Fixed file commands in programs (`COPY`, `MOVE`, `DELETE`, `RMDIR`) silently ending the program on device when the job took more than one slice; Grand Tour scene 7 now runs real file commands (FFS: and SDC:).
- Grand Tour phase 3: four-tile multitasking scene and a non-blocking UI scene (`IPRINT`, `BUSY`, `ALERT`, `CONFIRM`) with four new tile tasks.
- Fixed heap corruption (seen as `TG1WDT_SYS_RESET` with several tasks) when a filled `RECT` lay entirely outside a task's window.
- Scheduler runs time-budgeted batches of VM slices per `loop()` on ESP platforms: up to 3.4x faster
  integer loops on Tenstar, 1.8x mandelbrot on CYD; music timing unchanged (late=0). See
  `docs/test-results/scheduler-batching-2026-11-28.md`.

### Added
- `HEAP STATS` reports internal and PSRAM free/largest (`ifree`, `ilargest`, `psfree`, `pslargest`); new `ql32_tenstar_esp32s3_diag` env; Tenstar hardware test report `docs/test-results/tenstar-hardware-2026-11-28.md`; `examples/stress/bench.bas`.
- `examples/startup/startup.bas`: boot splash (large QL32 title; version, free memory and platform in the small font) that stays on screen after boot (held as a frozen image, ~40K, reclaimed automatically under memory pressure). Copy it to `FFS:/startup.bas` to run at boot. One shared source: layout is computed at run time from window size and font metrics so it is centred on every default resolution (host-tested at six sizes; only the CYD is hardware-verified). See `examples/startup/README.md`.

- Build: root `ql32.inc` is the single source of truth. `tools/sync_ql32_inc.py` (PlatformIO pre-script for every environment, and CMake configure) regenerates `data/ql32.inc` and the Tenstar board copy; the copies stay committed so `pio run -t uploadfs` works on a clean checkout, and the drift ctests remain.
- Fix: the Tenstar board and `data/` copies of `ql32.inc` had drifted from the root file (missing `KSys*`, `KCapability*`, `KFont*` constants); they are synchronised and two ctests keep them identical.
- Errors: using a built-in function name as a variable (`ln=3`, `PRINT ln`) names the function and the cause.
- Language: `ABS(x)` and `SGN(x)`;
- Language: `SQRT`, `LN`, `EXP`, `ATAN`; `CAPABILITY("display.width"/"display.height"/"display.depth")` numeric display properties; truthful `CAPABILITY("audio")` and `CAPABILITY("sdc")` on every profile.
- `examples/showcase/`: "The Grand Tour" framework (phase 1): director with run-time layout library, block-letter title, tiled worker scenes via `TASKVIEW`, keys N/space, P, Q, and a hands-free test mode. See `examples/showcase/README.md`.
- `examples/showcase/`: Grand Tour phase 2 scenes: palette cycling, fonts with a `GCOPY` scroller, binary64 versus binary32 math twins, and a procedural parallax.

### Fixed
- Tenstar: the default graphics window no longer extends under the console strip, so centred output (the startup splash) is fully visible.
- Platform `SYSINFO$(0)` now reports `QL32_VERSION_STRING` instead of a hardcoded `0.1.0`.

### Changed
- CYD: the default console strip is now 3 text rows (24 px) instead of 8 (64 px), leaving more of the screen to graphics windows. Use `WINDOW`/console bounds at runtime to change it.

## v0.1.0 - 2026-11-27

First release. The CYD (ESP32-2432S028) is the supported and hardware-tested target. Olimex, LILYGO VGA32 and Tenstar ESP32-S3 builds are experimental: build-verified in CI only, not yet tested on hardware.

### Added
- Compact byte-oriented program encoding with a decode ring (`QL32_COMPACT_CODE`), enabled on all ESP envs; host dual-run and compact-only test builds.
- Segmented program store and streaming lexer/compiler; program spill to `FFS:` recovery files with sidecar metadata (CYD).
- Relocation slab to coalesce heap holes after compile.
- Memory diagnostics: `HEAP STATS`, `HEAP FREEMAP`, `HEAP LIVEMAP` (CYD diagnostics build).
- `NETTIME$()` (SNTP, UTC) and `DISNET`.
- Digi-drum budget 8192 with a memory-based fallback and `[no drums]` indication.
- BASIC music player example (`examples/music-player`).
- Tests: compact ring-of-8 and truncate/append, EVAL/TRAP rollback conformance case, spill write-failure and missing-file tests.
- `VER` command and version in boot banners (`include/ql32/version.hpp`).
- `programSpillMinBytes`: programs under 4 KB are not spilled on the CYD (spill adds 1.5-2.4 s to RUN on FFS:); see `docs/test-results/CYD-spill-latency-2026-11-24.md`.
- CI workflow: host ctest matrix and PlatformIO builds.

- Program spill chooses its volume per RUN: `SDC:` when a card is present and accepts the write (~0.6 s for dirplayer, restore ~80 ms), otherwise `FFS:` (~2.4 s). Identical leftovers are adopted on either volume and the boot message lists recovery files on both. Override with `-DQL32_PROGRAM_SPILL_PREFERRED_PATH=\"\"` (FFS only).

### Fixed
- Orphan `.q32-run-*.meta` sidecars no longer exhaust the recovery-file slots and silently disable the spill.

### Changed
- Debug bar is off by default (enable with `DEBUGBAR ON`).
- Removed the non-building `esp32s3_tft` placeholder env (use `ql32_tenstar_esp32s3`).

### Known limits
- Only the CYD has full hardware testing. Olimex: manually verified (demo, music) by the maintainer, no full automated report. Tenstar: core and graphics tested (golden 16/16); audio, SD, WiFi, dirplayer untested. LILYGO: build-verified only.
- Full-screen CYD player: about 140K free / 40K largest at start, 75K / 11K while playing.
- WiFi/SNTP leaves about 16.5K pinned after disconnect.
