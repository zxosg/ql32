total = 0
FOR i = 1 TO 20000
  total = total + Mix(i, 3, 5)
END FOR i
PRINT total
DEFine FuNction Mix(a, b, c)
  LOCal x, y, z
  x = a + b
  y = x * c
  z = y - a
  RETurn z
END DEFine Mix
