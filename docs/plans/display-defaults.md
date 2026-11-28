# Display and console defaults ("factory reset") - analysis

Status: analysis only, no code. Requested by the user: a command that restores
display and console channels to default colours, fonts and sizes ("clean
factory settings"), with the defaults held as user-editable configuration, in
the spirit of Sinclair QL `WTV` / `WMON`.

## 1. What state exists today

Verified in `include/ql32/graphics/windowed_service.hpp`,
`src/graphics/windowed_service.cpp`, `src/language/interpreter.cpp` and the
CYD/Tenstar `main.cpp` files.

| State | Scope | Owner / storage | Reset today |
|---|---|---|---|
| Palette (16 entries on CYD, Tenstar, retro VGA; 256-slot array) | display-wide | `WindowedService::palette_` | Only at boot (`defaultPaletteColor`). No command, not on NEW/RUN/exit |
| INK, PAPER, OVER | per window (`Canvas`) | canvas fields, defaults ink 7 / paper 0 / Set | New window gets defaults; nothing resets an existing one |
| Text and graphics FONT / GFONT | per session + channel | `textFonts_`, `graphicsFonts_` | `resetTextFont`, `clearFontSelections` exist at service level; closed with the window |
| Window bounds | per session + channel | `sessionWindows_`, `defaultWindowBounds_` per channel | `resetWindows` (on break) drops windows to frozen frames and re-fits `#0` to its default bounds |
| `#0` console colours, cursor, rows/columns | CYD: `TftTextConsole` overlay (64 px); VGA: 2-row 8x8 | platform console, driven by callbacks | `reconfigure()` (rotation/mode only), `clear()` |
| Task viewport (origin/offset/canvas size) | per task | window manager | released when unused |
| GUPDATE mode, frame skip, owner | display-wide, ownership per session | `updateMode_`, `updateOwner_` | `resetUpdateState` on session end (#114) |
| Rotation | display-wide | `rotationDegrees_` | none (command only) |
| Display mode (`MODE`), `WINDOWMODE` | display-wide, supervisor-only | display mode service | none |
| Brightness | display-wide | presenter backlight (not persisted by design) | boot = full |
| Debug overlay / bar | display-wide | `debugOverlayEnabled_` | toggle only |
| TILE layout | window manager | positions | `TILE` re-layouts |
| Images, fonts, canvases | per session | freed at session end | n/a |

Observations:

* There is **no single "defaults" concept**. Defaults are scattered literals
  (`ink_ = 7`, `defaultPaletteColor`, `defaultWindowBounds_`, console colours).
* Existing resets are *event-driven* (break, session end, NEW), never
  *user-invoked*, and only touch windows/updates, never palette or colours.
* No configuration file mechanism exists other than `startup.bas` (compiled
  and run at boot on `FFS:`/`SDC:`; cannot issue supervisor commands per the
  comment in `esp32_cyd/main.cpp`). There is no `ql32.cfg`.
* QL precedent: `WTV`/`WMON` set the screen mode (256x256 TV vs 512x256
  monitor) and reset windows and colours as a side effect; `MODE 4/8`
  likewise. QL32's `MODE` already selects resolution/options, so a `WTV` /
  `WMON` clone would just be aliases of `MODE` names and add little.

## 2. Proposal

### 2.1 Commands

```
DEFAULTS                      ' reset the CURRENT session's channels to user defaults
DEFAULTS ALL                  ' supervisor: palette + every window + console
DEFAULTS FACTORY [ALL]        ' ignore the user file, use built-in ROM values
DEFAULTS SAVE                 ' write current settings to the defaults file
DEFAULTS LOAD [path$]         ' (re)read the user file (default location below)
```

Rationale for the name: `DEFAULTS` is short, QL-flavoured, and already
appears in the cheap-improvements idea list. `DISPLAY RESET` was considered;
it reads well but `DISPLAY` is not an existing keyword family, so a new
statement word costs the same and is less discoverable than the plain verb.
`WTV` / `WMON` are provided only as optional thin aliases of
`MODE`+`DEFAULTS ALL` (see 2.5), not as the primary design.

Semantics, by scope:

* `DEFAULTS` (any task, no privilege): for the calling session only: every
  open window/channel gets ink/paper/over, text and graphics font, cursor
  position, scale, border/strip equivalents reset; windows are restored to
  their default bounds; GUPDATE state is reset (`resetUpdateState`, same
  ownership rule as #114: a task never resets what another owns). The palette
  is **not** touched, because it is display-wide (see BLIT palette model).
* `DEFAULTS ALL` (supervisor only, like `MODE`/`WINDOWMODE`): additionally
  resets the palette, `#0` console colours/size/font, brightness to the saved
  value (full if unset), display mode and rotation, and the debug-bar state
  if saved. It does not kill tasks and does not touch files or music.
* `DEFAULTS FACTORY` is the same scopes but sources the built-in table, so
  a broken or edited file can always be bypassed.
* `NEW`, `RUN` and break stay as they are. Defaults are **not** applied
  implicitly on `RUN` (surprising, slower, and it would erase a palette the
  user just set). Optional later: `OPTION DEFAULTS ON RUN`.

### 2.2 What a "defaults" record contains

A small fixed struct, ~100 bytes of RAM:

```
display: mode id, rotation, brightness, debug bar
palette: 16 x RGB (only first N for the active profile)
console (#0): ink, paper, font name, rows/cols or height px
channel defaults (#1,#2..): ink, paper, over, font, gfont
```

Window geometry is *not* stored as absolute pixels (it must survive different
boards and rotations); it is stored as profile defaults only, i.e. always the
board's built-in layout. Only colours, fonts, palette, mode, rotation,
brightness and debug bar are user-configurable. Per-task viewport is derived.

### 2.3 Configuration file

* Location: `FFS:ql32.cfg`, falling back to `SDC:ql32.cfg`, same lookup order
  as `startup.bas`. Per-board override
  `boards/<profile>/ql32.cfg` is possible later but not needed.
* Format: plain text, one `KEY value` per line, `;` or `'` comments, e.g.

```
' QL/32 display defaults
MODE 0
ROTATION 0
BRIGHTNESS 255
PALETTE 0 000000
PALETTE 1 0000AA
CONSOLE.INK 7
CONSOLE.PAPER 0
CONSOLE.FONT "system8"
CHANNEL.INK 7
CHANNEL.PAPER 0
CHANNEL.FONT "system8"
```

  Chosen over a BASIC script because: it is parseable without the compiler
  (usable before the scheduler exists), it cannot run arbitrary code at
  boot, it is bounded in size (reject files over 2 KB), and users can edit it
  with the on-device editor or on a PC. Parser is ~150 lines and shared
  between host and firmware (no platform types).
* `DEFAULTS SAVE` writes the file atomically (write temp, rename) and uses
  the same bounded-length rules as other file commands; it refuses on a
  read-only or missing device with a trappable error.

### 2.4 When defaults are applied

1. **Boot**: built-in factory values first (so the display always works), then
   `ql32.cfg` if present and valid, then `startup.bas`. One line to the debug
   output on rejection, never a prompt.
2. On `DEFAULTS` / `DEFAULTS ALL` / `DEFAULTS LOAD`.
3. Never implicitly on RUN, NEW, or task exit (task exit already restores the
   updates state via #114 and window cleanup).

### 2.5 Safety

* Every key is validated (range, known font, mode exists on this board); an
  invalid key is skipped, the rest still apply, and the first error is
  reported with its line number.
* Invalid or unreadable file == factory values. A file that selects a mode or
  rotation the panel cannot show is ignored for that key. Because boot applies
  factory *then* user, a bad file cannot leave the display unusable.
* Ink equal to paper in the console is rejected (illegible).
* `DEFAULTS FACTORY ALL` also works from the serial monitor when the screen is
  unreadable, since the console is mirrored to USB serial.
* Supervisor-only for display-wide parts, matching `MODE`.

### 2.6 QL compatibility

`WTV` and `WMON` are optional aliases: `WMON` = `DEFAULTS FACTORY ALL` at the
board's default (monitor-like) mode; `WTV` = the same at the board's low
resolution mode where one exists. On the CYD (single 320x240 mode) both would
map to the same reset. Recommendation: **skip them in the first PR**, document
`DEFAULTS` as the QL32 spelling, and add the aliases only if users ask. QL32
does not claim SMSQ/E compatibility for these (QL32-specific, per the
contribution guide).

### 2.6.1 Per board

* CYD: 16-colour palette, `#0` is the fixed 64 px overlay (colour/font apply
  to it; its size is not configurable), brightness via LEDC, mode list is one
  entry. Config on FFS:.
* Tenstar ESP32-S3: same model, its own backlight pin, config on FFS: or SDC:;
  its `ql32.inc` is a generated copy (no relevance here).
* FabGL/VGA: 2-row 8x8 console, palette is the VGA 16-colour table, multiple
  modes, brightness reports unsupported and the key is ignored with a warning.
* Host: fake presenter; the parser and merge logic are fully host-testable.

### 2.7 Interactions

* **BLIT palette model (#116)**: palette is display-wide, so session-level
  `DEFAULTS` leaves it alone; `DEFAULTS ALL` and `DEFAULTS FACTORY` restore
  it, giving the user the "get my colours back after viewing an image with its
  own palette" command that plan left open. Palette ownership/restore on task
  exit, if adopted, should call the same internal `restorePalette()`.
* **Sprites plan**: sprites keep save-under in raw indices; resetting the
  palette or mode must invalidate them. `DEFAULTS ALL` must call the same
  invalidate hook as `MODE`.
* **Multi-task**: per-session `DEFAULTS` only touches windows owned by the
  caller; display-wide pieces are supervisor-only and respect GUPDATE
  ownership. A task cannot reset the console while another task owns it.
* **Fonts**: user defaults refer to fonts by name; unloaded or missing fonts
  fall back to the built-in.

### 2.8 Cost

* Flash: parser + 2 commands + struct, roughly 3-4 KB. RAM: ~100 B record,
  no heap beyond a transient 2 KB read buffer. CYD heap impact is negligible
  and nothing persists in RAM beyond the record.
* The defaults table replaces the scattered literals (small refactor), which
  also gives one source of truth.

### 2.9 Tests

* Host: parser (comments, bad keys, oversize, duplicates), merge order
  factory -> user, `DEFAULTS` leaves other session's windows alone,
  `DEFAULTS ALL` supervisor-only (`Unavailable` otherwise), palette restored,
  SAVE then LOAD round trip, missing device trappable, invalid ink==paper
  refused, FACTORY ignores a corrupt file.
* Golden/device: reset after a program changes palette, fonts, colours,
  windows; `@SCREEN` capture compared to a fresh boot (debug bar on, no
  FORMAT).

## 3. Options considered

| Option | Verdict |
|---|---|
| A. `DEFAULTS` + `ql32.cfg` (recommended) | one verb, bounded text config, safe fallback |
| B. Only `MODE` aliases `WTV`/`WMON` | cheap but does not cover palette/fonts/config |
| C. Config as BASIC script (`startup.bas` section) | flexible, but runs code before the scheduler, harder to validate, can brick |
| D. Reset implicitly on RUN | surprising and erases the palette |

## 4. Recommendation and effort

Option A, staged:

1. Internal `DisplayDefaults` struct and factory table; refactor literals;
   `DEFAULTS` (session) and `DEFAULTS ALL` / `FACTORY`: 1 day.
2. `ql32.cfg` parser, boot-time apply, `DEFAULTS LOAD` / `SAVE`, tests, docs:
   1-1.5 days.
3. Per-board verification on CYD/Tenstar/VGA (needs boards, debug bar on,
   no FORMAT): 0.5 day.
4. Optional `WTV`/`WMON` aliases and `OPTION DEFAULTS ON RUN`: 0.25 day.

Total about 3 days. Risks: console overlay on the CYD is partly separate from
window state (needs the existing callbacks to cover colour *and* font);
display-wide reset racing with a task that owns GUPDATE (mitigate with the
#114 rule and supervisor-only); users saving an unusable palette (mitigated by
the ink != paper check and `FACTORY`).

## 5. Open questions for the user

1. Name: `DEFAULTS` (recommended) or `DISPLAY RESET`? Provide `WTV`/`WMON`
   aliases now or later?
2. Should plain `DEFAULTS` be allowed for any task (recommended, session
   scoped) with only `ALL` supervisor-only?
3. Config format: text `KEY value` file (recommended) or a `startup.bas`
   style script?
4. Which settings are user-configurable: colours/fonts/palette/mode/rotation
   /brightness/debug bar (recommended). Should window geometry be too?
5. Should defaults ever apply automatically on `RUN`/task start (off by
   default in this proposal)?
6. Config location order `FFS:` then `SDC:`, one file for all boards, or a
   per-board file?
