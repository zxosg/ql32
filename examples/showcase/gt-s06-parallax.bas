REM Scene 6: three-layer parallax built from procedural columns, scrolled with GCOPY.
INCLUDE "gt-layout.bas"
w = DispW()
h = StageH()
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
CLS
bh = INT(h / 3)
t = 0
FOR frame = 1 TO 100000
  t = t + 1
  REM Even pixel shifts keep GCOPY on the byte-aligned fast path (4-bit windows).
  GCOPY 2, 0, w - 2, bh, 0, 0, 0, 1
  GCOPY 4, bh, w - 4, bh, 0, bh, 0, 1
  GCOPY 6, bh * 2, w - 6, h - bh * 2, 0, bh * 2, 0, 1
  INK 0
  RECT w - 2, 0, 2, bh, 1
  IF INT(RND(4)) = 0 THEN
    INK 7
    PLOT w - 2, INT(RND(bh))
  END IF
  FOR k = 0 TO 3
    INK 0
    LINE w - 4 + k, bh, w - 4 + k, bh * 2 - 1
    hill = 6 + INT((SIN((t * 4 + k) / 17) + 1) * (bh - 12) / 2)
    INK 2
    LINE w - 4 + k, bh * 2 - hill, w - 4 + k, bh * 2 - 1
  END FOR k
  FOR k = 0 TO 5
    INK 6
    IF INT((t * 6 + k) / 12) MOD 2 = 0 THEN INK 5
    LINE w - 6 + k, bh * 2, w - 6 + k, h - 1
  END FOR k
  GUPDATE
  PAUSE 1
END FOR frame
