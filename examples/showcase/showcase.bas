REM QL/32: The Grand Tour - director. Keys: SPACE/N next, P previous, Q quit.
REM Test mode: autoSecs > 0 advances scenes hands-free; holdScene = N stops with scene N on screen.
REM Upload every gt-*.bas file next to this one; run with: LOAD "FFS:/showcase.bas" then RUN.
INCLUDE "gt-layout.bas"
INCLUDE "gt-title.bas"
DIM t(5)
w = GWIDTH()
h = GHEIGHT()
scenes = 11
autoSecs = 0
holdScene = -1
ticks = 0
scene = 0
free0 = 0
TRAP free0 = FREE(0)
REPeat tour
  IF scene = 0 THEN
    Title w, h, "THE GRAND TOUR", "v" + SYSINFO$(0), "space = next, Q = quit"
  END IF
  IF scene >= 1 AND scene <= 9 THEN
    PAPER 0
    CLS
    sh = StageH()
    IF sh > h - 14 THEN sh = h - 14
    IF scene = 1 THEN
      t(0) = TASK("FFS:/gt-s01-palette.bas")
      cap$ = "PALROT / PALFADE: 16 colours"
    END IF
    IF scene = 2 THEN
      t(0) = TASK("FFS:/gt-s02-fonts.bas")
      cap$ = "4 fonts + GCOPY scroller"
    END IF
    IF scene = 3 THEN
      t(0) = TASK("FFS:/gt-s03-double.bas")
      t(1) = TASK("FFS:/gt-s03-single.bas")
      cap$ = "OPTION math: 64 vs 32 bit"
    END IF
    IF scene = 4 THEN
      t(0) = TASK("FFS:/gt-s06-parallax.bas")
      cap$ = "GCOPY parallax, no sprites"
    END IF
    IF scene = 5 OR scene = 6 THEN
      t(0) = TASK("FFS:/gt-s04-mandel.bas")
      t(1) = TASK("FFS:/gt-s04-balls.bas")
      t(2) = TASK("FFS:/gt-s04-sine.bas")
      t(3) = TASK("FFS:/gt-s04-info.bas")
      cap$ = "4 tasks at 4 different paces"
      IF scene = 6 THEN cap$ = "UI never blocks the tiles"
    END IF
    IF scene = 7 THEN
      t(0) = TASK("FFS:/gt-s08-sound.bas")
      cap$ = "BEEP waveforms + VTX music"
    END IF
    IF scene = 8 THEN
      t(0) = TASK("FFS:/gt-s07-files.bas")
      cap$ = "COPY / MOVE / DELETE / RMDIR"
    END IF
    IF scene = 9 THEN
      t(0) = TASK("FFS:/gt-s09-lang.bas")
      cap$ = "EVAL, recursion, TRAP, SELect, DATA"
    END IF
    GFONT 1, 0
    INK 7
    TEXT 4, sh + 2, cap$
    GUPDATE
    IF scene = 5 OR scene = 6 THEN
      TASKVIEW t(0), 0, 0, TileW(), TileH()
      TASKVIEW t(1), TileW(), 0, TileW(), TileH()
      TASKVIEW t(2), 0, TileH(), TileW(), TileH()
      TASKVIEW t(3), TileW(), TileH(), TileW(), TileH()
    END IF
    IF scene = 3 THEN
      TASKVIEW t(0), 0, 0, TileW(), sh
      TASKVIEW t(1), TileW(), 0, TileW(), sh
    END IF
    IF scene = 7 OR scene = 9 THEN TASKVIEW t(0), 0, INT(sh / 6), w, INT(sh * 2 / 3)
    IF scene = 1 OR scene = 2 OR scene = 4 OR scene = 8 THEN
      TASKVIEW t(0), 0, 0, w, sh
    END IF
  END IF
  IF scene = 6 THEN
    PAUSE 1500
    IPRINT "Toast: tiles keep running", 2
    PAUSE 2500
    BUSY "Busy badge, no blocking"
    PAUSE 2000
    BUSY OFF
    IF autoSecs = 0 THEN
      ALERT "Grand Tour", "ALERT blocks only this session."
      ok = CONFIRM("Grand Tour", "Tiles still animating. Go on?")
    END IF
  END IF
  IF scene = 10 THEN
    f0 = 0
    f1 = 0
    TRAP f0 = FREE(0)
    TRAP f1 = FREE(1)
    Title w, h, "THE END", "free " + STR$(free0) + " -> " + STR$(f0) + " largest " + STR$(f1), SYSINFO$(2)
  END IF
  IF scene = holdScene THEN
    PAUSE 6000
    STOP
  END IF
  ticks = 0
  REPeat wait
    k = 0
    IF autoSecs > 0 THEN
      PAUSE 200
    ELSE
      k = INKEY(200)
    END IF
    ticks = ticks + 1
    IF autoSecs > 0 AND ticks >= autoSecs * 5 THEN k = 32
    IF k = 32 OR k = 110 OR k = 78 THEN
      scene = scene + 1
      EXIT wait
    END IF
    IF k = 112 OR k = 80 THEN
      scene = scene - 1
      EXIT wait
    END IF
    IF k = 113 OR k = 81 THEN
      scene = scenes
      EXIT wait
    END IF
  END REPeat wait
  FOR i = 0 TO 5
    IF t(i) > 0 THEN KILL t(i)
    t(i) = 0
  END FOR i
  TRAP MUSIC STOP
  IF scene < 0 THEN scene = 0
  IF scene >= scenes THEN EXIT tour
END REPeat tour
CLS
PRINT "Grand Tour finished"
