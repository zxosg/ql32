REM Scene 6: three-layer parallax built from procedural strips, scrolled with GCOPY.
REM Strips are single RECTs and the far layer moves at half rate: fewer VM statements per frame.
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
  GCOPY 4, bh, w - 4, bh, 0, bh, 0, 1
  GCOPY 6, bh * 2, w - 6, h - bh * 2, 0, bh * 2, 0, 1
  IF t MOD 2 = 0 THEN
  GCOPY 2, 0, w - 2, bh, 0, 0, 0, 1
  INK 0
  RECT w - 2, 0, 2, bh, 1
  IF INT(RND(4)) = 0 THEN
    INK 7
    PLOT w - 2, INT(RND(bh))
  END IF
  END IF
  INK 0
  RECT w - 4, bh, 4, bh, 1
  INK 2
  FOR k = 0 TO 3
    hill = 6 + INT((SIN((t * 4 + k) / 17) + 1) * (bh - 12) / 2)
    RECT w - 4 + k, bh * 2 - hill, 1, hill, 1
  END FOR k
  INK 6
  IF INT(t / 2) MOD 2 = 0 THEN INK 5
  RECT w - 6, bh * 2, 6, h - bh * 2, 1
  GUPDATE
END FOR frame
