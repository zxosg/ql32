10 zz = OPEN(2)
20 CHANNEL #1 TO #zz
30 me = MYTASK()
40 mem "start"
60 PAUSE 50
70 mem "debugbar-on"
80 DIM id(6)
90 FOR n = 1 TO 6
100   TRAP id(n) = TASK("FFS:/worker.bas", 0, STR$(me))
110   IF ERR <> 0 THEN PRINT #1; "SPAWN "; n; " FAILED "; ERR$(ERR): EXIT n
120   PAUSE 50
130   mem "workers=" & STR$(n)
140 END FOR n
150 nw = n - 1
160 IF nw > 6 THEN nw = 6
170 FOR n = 1 TO nw: MSGSEND id(n), "ping": NEXT n
180 PAUSE 100
190 drain
200 FOR n = 1 TO nw: MSGSEND id(n), "grow": NEXT n
210 PAUSE 150
220 drain
230 mem "after-grow"
240 FOR n = 1 TO nw: MSGSEND id(n), "shrink": NEXT n
250 PAUSE 150
260 drain
270 mem "after-shrink"
280 FOR n = 1 TO nw: MSGSEND id(n), "grow": NEXT n
290 PAUSE 150
300 drain
310 mem "after-regrow"
330 FOR n = 1 TO nw: KILL id(n): PAUSE 20: NEXT n
340 PAUSE 100
350 FOR n = 1 TO nw: KILL id(n): NEXT n
360 PAUSE 100
370 mem "killed"
380 PRINT #1; "ORCH-DONE"
390 STOP
1000 DEFine PROCedure mem(t$)
1010 PRINT #1; "MEM|"; t$; "|"; FREE(0); "|"; FREE(1); "|"; FREE(2)
1020 END DEFine mem
1100 DEFine PROCedure drain
1110 LOCal m$
1120 REPeat d
1130   m$ = MSGRECV$()
1140   IF m$ = "" THEN EXIT d
1150   PRINT #1; m$
1160 END REPeat d
1170 END DEFine drain
