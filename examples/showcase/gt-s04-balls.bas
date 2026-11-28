REM Scene 4 tile: three bouncing balls.
INCLUDE "gt-layout.bas"
w = TileW()
h = TileH()
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
CLS
DIM x(2)
DIM y(2)
DIM dx(2)
DIM dy(2)
FOR i = 0 TO 2
  x(i) = 20 + i * 30
  y(i) = 10 + i * 15
  dx(i) = 2 + i
  dy(i) = 3 - i
END FOR i
REPeat show
  FOR i = 0 TO 2
    INK 0
    bx = x(i)
    by = y(i)
    CIRCLE bx, by, 6, 1
    x(i) = x(i) + dx(i)
    y(i) = y(i) + dy(i)
    IF x(i) < 7 OR x(i) > w - 8 THEN dx(i) = -dx(i)
    IF y(i) < 7 OR y(i) > h - 8 THEN dy(i) = -dy(i)
    INK 2 + i * 2
    bx = x(i)
    by = y(i)
    CIRCLE bx, by, 6, 1
  END FOR i
  GUPDATE
  PAUSE 1
END REPeat show
