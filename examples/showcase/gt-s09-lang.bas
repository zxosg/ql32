REM Scene 9: language features: EVAL plotter, recursion, TRAP/RAISE, SELect on strings, DATA/READ pixel art.
INCLUDE "gt-layout.bas"
DEFine FuNction Hanoi(n)
  IF n = 0 THEN RETurn 0
  RETurn 2 * Hanoi(n - 1) + 1
END DEFine Hanoi
DEFine FuNction Fib(n)
  IF n < 2 THEN RETurn n
  RETurn Fib(n - 1) + Fib(n - 2)
END DEFine Fib
DEFine FuNction Kind$(w$)
  SELect ON w$
    = "A" TO "M": RETurn "first half"
    = "N" TO "Z": RETurn "second half"
    = REMAINDER: RETurn "other"
  END SELect
END DEFine Kind$
w = DispW()
h = INT(StageH() * 2 / 3)
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
INK 7
CLS
GFONT 1, 0
ph = INT(h / 2)
INK 1
LINE 0, INT(ph / 2), w - 1, INT(ph / 2)
fx$ = "SIN(x * 3) * 0.9"
gx$ = "COS(x * 2) * x / 3"
hx$ = "SIN(x * 7) / 3"
FOR k = 0 TO 2
  IF k = 0 THEN
    f$ = fx$
    INK 2
  END IF
  IF k = 1 THEN
    f$ = gx$
    INK 6
  END IF
  IF k = 2 THEN
    f$ = hx$
    INK 4
  END IF
  FOR i = 0 TO w - 1 STEP 3
    x = (i / w) * 6.2832 - 3.1416
    y = EVAL(f$)
    yy = INT(ph / 2) - INT(y * (ph / 2 - 2))
    IF i = 0 THEN
      oy = yy
    ELSE
      LINE i - 3, oy, i, yy
      oy = yy
    END IF
  END FOR i
  GUPDATE
END FOR k
INK 7
TEXT 4, 2, "EVAL(f$) plots 3 strings"
r = ph + 4
hn = Hanoi(10)
fb = Fib(15)
TEXT 4, r, "Hanoi(10) = " + STR$(hn) + " moves, Fib(15) = " + STR$(fb)
r = r + 11
TRAP RAISE 6
ec = ERR()
INK 2
TEXT 4, r, "RAISE 6 trapped: " + ERR$(ec)
r = r + 11
INK 6
TEXT 4, r, "SELect: G " + Kind$("G") + ", T " + Kind$("T") + ", 7 " + Kind$("7")
r = r + 11
RESTORE
INK 5
FOR py = 0 TO 7
  READ row$
  FOR px = 0 TO 7
    IF row$(px + 1) = "#" THEN RECT w - 40 + px * 4, ph + 4 + py * 4, 4, 4, 1
  END FOR px
END FOR py
GUPDATE
DATA "..##.##.", ".#######", ".#######", ".#######", "..#####.", "...###..", "....#...", "........"
PAUSE 100000
