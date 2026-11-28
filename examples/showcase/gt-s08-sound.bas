REM Scene 7: BEEP waveforms, then a tiny VTX song with a time bar and visualiser. Without audio the shapes still draw.
INCLUDE "gt-layout.bas"
DEFine FuNction Wave(kind, p)
  p = p - INT(p)
  IF kind = 0 THEN
    IF p < 0.5 THEN RETurn 1
    RETurn -1
  END IF
  IF kind = 1 THEN RETurn SIN(p * 6.2832)
  IF kind = 2 THEN
    IF p < 0.5 THEN RETurn 4 * p - 1
    RETurn 3 - 4 * p
  END IF
  RETurn 2 * p - 1
END DEFine Wave
DEFine PROCedure Shape(kind, x0, y0, bw, bh, c)
  INK c
  oy = y0 + INT(bh / 2)
  FOR i = 0 TO bw - 1 STEP 2
    yy = y0 + INT(bh / 2) - INT(Wave(kind, i * 2 / bw) * (bh / 2 - 1))
    IF i > 0 THEN LINE x0 + i - 2, oy, x0 + i, yy
    oy = yy
  END FOR i
END DEFine Shape
w = DispW()
h = INT(StageH() * 2 / 3)
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
CLS
GFONT 1, 0
audio = CAPABILITY("audio")
bw = INT(w / 4) - 4
bh = INT(h / 3)
DIM nm$(3)
nm$(0) = "SQUARE"
nm$(1) = "SINE"
nm$(2) = "TRIANGLE"
nm$(3) = "SAW"
FOR k = 0 TO 3
  Shape k, 2 + k * (bw + 4), 4, bw, bh, 5
  INK 7
  TEXT 4 + k * (bw + 4), bh + 8, nm$(k)
END FOR k
GUPDATE
FOR k = 0 TO 3
  Shape k, 2 + k * (bw + 4), 4, bw, bh, 2
  GUPDATE
  IF audio = 1 THEN
    BEEP 350, 330 + k * 110, k
  ELSE
    PAUSE 350
  END IF
  Shape k, 2 + k * (bw + 4), 4, bw, bh, 5
END FOR k
INK 7
song$ = "FFS:/gt-lyra.vtx"
IF audio = 1 THEN
  TRAP MUSIC PLAY song$
  PAUSE 600
END IF
t = 0
REPeat show
  PAPER 0
  INK 0
  RECT 0, bh + 22, w, h - bh - 22, 1
  INK 7
  IF audio = 1 THEN
    ttl$ = MUSIC TITLE$()
    mlen = MUSIC LEN()
    mpos = MUSIC POS()
    TEXT 4, bh + 22, "VTX: " + ttl$
    IF mlen > 0 THEN
      INK 4
      RECT 4, bh + 36, INT((w - 8) * mpos / mlen) + 1, 4, 1
    END IF
  ELSE
    TEXT 4, bh + 22, "no audio on this board"
  END IF
  nb = 16
  bwid = INT((w - 8) / nb)
  FOR b = 0 TO nb - 1
    v = SIN(t / 5 + b * 0.7) * COS(t / 11 + b * 0.3)
    v = v * v
    hh = 2 + INT(v * (h - bh - 52))
    INK 1 + b MOD 7
    RECT 4 + b * bwid, h - 2 - hh, bwid - 2, hh, 1
  END FOR b
  t = t + 1
  GUPDATE
  PAUSE 5
END REPeat show
