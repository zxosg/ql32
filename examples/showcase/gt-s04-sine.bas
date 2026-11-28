REM Scene 4 tile: a rippling sine/cosine ribbon grid, repainted each frame at a slower pace.
INCLUDE "gt-layout.bas"
w = TileW()
h = TileH()
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
t = 0
REPeat show
  CLS
  FOR row = 0 TO 7
    INK 1 + row MOD 7
    base = 12 + row * INT((h - 24) / 8)
    py = base
    FOR px = 0 TO w - 1 STEP 8
      yy = base + INT(SIN(px / 14 + t / 6 + row / 2) * COS(px / 31 - t / 9) * 8)
      IF px > 0 THEN LINE px - 8, py, px, yy
      py = yy
    END FOR px
  END FOR row
  t = t + 1
  GUPDATE
  PAUSE 4
END REPeat show
