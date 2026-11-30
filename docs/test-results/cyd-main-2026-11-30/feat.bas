10 zz = OPEN(2)
20 CHANNEL #1 TO #zz
30 mem "start"
40 DIM a%(999)
50 mem "dim1000"
60 FOR i = 0 TO 999: a%(i) = i: NEXT i
70 fillv a%(100 TO 599), 500
80 PRINT #1; "view "; a%(100); " "; a%(599); " "; sumv(a%(0 TO 9), 10)
90 mem "views"
100 p = 1: q = 2: swap p, q: PRINT #1; "ref "; p; q
110 locarr 3000
120 mem "localarr"
130 EXEC "x = 5: PRINT #1; x"
140 FOR i = 1 TO 300: EXEC "x = x + 1": NEXT i
150 PRINT #1; "exec "; x
160 mem "exec"
190 DIM c%(8000)
200 mem "dim8000"
210 STOP
1000 DEFine PROCedure mem(t$)
1010 PRINT #1; "MEM|"; t$; "|"; FREE(0); "|"; FREE(1); "|"; FREE(2)
1020 END DEFine mem
1100 DEFine PROCedure fillv(v%, n)
1110 LOCal k
1120 FOR k = 0 TO n - 1: v%(k) = 7: NEXT k
1130 END DEFine fillv
1200 DEFine FuNction sumv(v%, n)
1210 LOCal t, k
1220 FOR k = 0 TO n - 1: t = t + v%(k): NEXT k
1230 RETurn t
1240 END DEFine sumv
1300 DEFine PROCedure swap(REF x, REF y)
1310 LOCal t
1320 t = x: x = y: y = t
1330 END DEFine swap
1400 DEFine PROCedure locarr(n)
1410 LOCal z%(n)
1420 z%(n - 1) = 9
1430 PRINT #1; "local "; z%(n - 1); " "; FREE(1)
1440 END DEFine locarr
