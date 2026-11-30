10 REMark QL/32 language-evolution features (ADR-004..011)
20 a = 0
30 IF a <> 0 AND 10 / a > 1 THEN PRINT "bad" ELSE PRINT "short-circuit"
40 IF a = 0 OR 10 / a > 1 THEN PRINT "short-circuit or"
50 PRINT "ab" & "cd" & STR$(3)
60 p = 10: q = 20
70 swap p, q
80 PRINT p; " "; q
90 addn 1
100 addn 1, 2
110 s$ = "hello"
120 s$(1 TO 2) = "XY"
130 PRINT s$
140 localarray
150 DIM big%(20000)
160 big%(19999) = 123456
170 PRINT big%(19999)
180 total = 0
190 FOR i = 1 TO 20000: total = total + i * 2: NEXT i
200 PRINT total
210 STOP
1000 DEFine PROCedure swap(REF x, REF y)
1010 LOCal t
1020 t = x: x = y: y = t
1030 END DEFine swap
1100 DEFine PROCedure addn(n, m = 7)
1110 PRINT n + m
1120 END DEFine addn
1200 DEFine PROCedure localarray
1210 LOCal z%(3)
1220 z%(2) = 5
1230 PRINT z%(2)
1240 END DEFine localarray
