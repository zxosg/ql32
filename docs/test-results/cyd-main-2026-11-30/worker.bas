30 par = VAL(ARG$())
40 me = MYTASK()
50 WINDOW 0, 0, 100, 80
60 GUPDATE 0
70 t = 0
80 REPeat lp
90   m$ = MSGRECV$()
100   IF m$ = "grow" THEN
110     TRAP WINDOW 0, 0, 150, 100
120     MSGSEND par, "W" & STR$(me) & " grow err=" & STR$(ERR)
130   END IF
140   IF m$ = "shrink" THEN
150     TRAP WINDOW 0, 0, 60, 40
160     MSGSEND par, "W" & STR$(me) & " shrink err=" & STR$(ERR)
170   END IF
180   IF m$ = "ping" THEN MSGSEND par, "W" & STR$(me) & " pong"
190   CLS
200   FOR k = 0 TO 5: LINE 0, k * 10, 40 + t MOD 20, 60: NEXT k
210   t = t + 1
220   GUPDATE
230   PAUSE 3
240 END REPeat lp
