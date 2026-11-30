DIM a%(9)
FOR i = 0 TO 9: a%(i) = i * 10: NEXT i
DEFine PROCedure fill(v%, n)
  FOR k = 0 TO n - 1: v%(k) = 100 + k: NEXT k
END DEFine fill
DEFine FuNction sum(v%, n)
  LOCal t, k
  FOR k = 0 TO n - 1: t = t + v%(k): NEXT k
  RETurn t
END DEFine sum
DEFine PROCedure inner(w%)
  w%(0) = -1
END DEFine inner
DEFine PROCedure outer(v%)
  inner v%(1 TO 2)
  v%(0) = v%(0) + 1
END DEFine outer
DIM b%(3)
DEFine PROCedure swapped(b%, a%)
  inner b%(1 TO 2)
END DEFine swapped
swapped a%, b%
PRINT a%(1); "|"; b%(1)
a%(1) = 10
fill a%(3 TO 5), 3
PRINT a%(2); "|"; a%(3); "|"; a%(5); "|"; a%(6)
PRINT sum(a%(1 TO 2), 2)
outer a%(7 TO 9)
PRINT a%(7); "|"; a%(8); "|"; a%(9)
TRAP fill a%(8 TO 12), 1
PRINT ERR
TRAP PRINT sum(a%(0 TO 1), 3)
PRINT ERR
DIM g(2999)
total = 0
FOR i = 0 TO 2999: g(i) = i: total = total + g(i): NEXT i
PRINT total
DEFine PROCedure two(p%, q%)
  p%(0) = 7: q%(0) = 8
END DEFine two
two a%(0 TO 1), a%(2 TO 3)
PRINT a%(0); "|"; a%(1); "|"; a%(2); "|"; a%(3)
TRAP fill a%(0 TO 1), 1 / 0
PRINT ERR
PRINT sum(a%, 4)
