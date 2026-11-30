10 REMark Restricted EXEC (ADR-013)
20 x = 1
30 EXEC "x = x + 41: PRINT x"
40 total = 0
50 EXEC "bump 5: bump 6"
60 PRINT total
70 scoped
80 EXEC "PRINT 1 AND 0 OR 1"
90 TRAP EXEC "x = 1 / 0"
100 PRINT "trapped"; ERR
110 FOR i = 1 TO 200: EXEC "x = x + 1": NEXT i
120 PRINT x
130 DEFine PROCedure bump(n)
140   total = total + n
150 END DEFine bump
160 DEFine PROCedure scoped
170   LOCal v
180   v = 7
190   EXEC "v = v * 2"
200   PRINT v
210 END DEFine scoped
