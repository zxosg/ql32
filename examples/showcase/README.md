# QL/32: The Grand Tour

A guided showcase of QL/32 (plan: `docs/plans/showcase-demo-plan.md`). It is opt-in: it is
not `startup.bas`.

## Files

| File | Role |
| --- | --- |
| `showcase.bas` | Director: runs foreground (`RUN`) because `TASKVIEW` is supervisor-only. |
| `gt-layout.bas` | Display size from `SYSINFO$(3)`, tile size helpers. INCLUDEd, so kept tiny. |
| `gt-title.bas` | Block-letter title proc used by the boot and finale screens. |
| `gt-s01-palette.bas` | Scene 1: concentric rectangles, `PALROT`, `PALFADE`. |
| `gt-s02-fonts.bas` | Scene 2: four fonts and a `GCOPY` scroller. |
| `gt-s03-double.bas`, `gt-s03-single.bas`, `gt-mathbody.bas`, `gt-optsingle.bas` | Scene 3: the same maths under binary64 and `OPTION KOptMathSingle`, side by side. |
| `gt-s06-parallax.bas` | Scene 4: three-layer procedural parallax with `GCOPY`. |
| `gt-s04-mandel.bas`, `gt-s04-balls.bas`, `gt-s04-sine.bas`, `gt-s04-info.bas` | Scenes 5 and 6: four tile tasks at four paces (zooming Mandelbrot, bouncing balls, sine ribbons, live memory read-out). Scene 6 adds `IPRINT`/`BUSY` toasts and, interactively, `ALERT` and `CONFIRM` that block only the director while the tiles keep running. Autorun (`autoSecs > 0`) skips the blocking dialogs. |
| `gt-s08-sound.bas`, `gt-lyra.vtx` | Scene 7: `BEEP` waveforms drawn and played, then the bundled VTX song with a time bar and animated bars. Skipped gracefully (text only) when `CAPABILITY("audio")` is 0. |
| `gt-s07-files.bas` | Scene 8: real `COPY`/`MOVE`/`DELETE`/`RMDIR` (FORCE) on `FFS:`, and `SDC:` when present. |
| `gt-s09-lang.bas` | Scene 9: `EVAL` function plotter, recursion (`Hanoi`, `Fib`), `TRAP`/`RAISE` with `ERR$`, `SELect ON` on strings, `DATA`/`READ` pixel art. |

## Run

Copy every `gt-*.bas`, `gt-lyra.vtx` and `showcase.bas` to `FFS:/`, then (the `INCLUDE`d files
resolve on the same drive as the file that includes them, so nothing needs to be on `SDC:`):

```
LOAD "FFS:/showcase.bas"
RUN
```

Keys: `SPACE` or `N` next, `P` previous, `Q` quit. Layout is computed at run time, so one
source serves every board; only the CYD and Tenstar are hardware-verified.
On boards without audio or an SD card the sound and `SDC:` steps are skipped.

## Test mode

`autoSecs > 0` advances scenes without keys; `holdScene = N` ends the run with `STOP` while
scene N stays on screen for 6 seconds before `STOP`, so `SCREEN` can capture it. The host test
(`testShowcaseBootSceneIsCentredAtDefaultResolutions`) checks the boot scene is centred at six
resolutions.
