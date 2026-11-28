REM Scene 7: file commands in a sandbox, cleaned up at the end. SDC: steps run only when CAPABILITY("sdc") is true.
INCLUDE "gt-layout.bas"
WINDOW 0, 0, DispW(), StageH()
GUPDATE 0
PAPER 0
CLS
GFONT 1, 0
DEFine PROCedure Say(row, c, msg$)
  INK c
  TEXT 4, 4 + row * 11, msg$
  GUPDATE
  PAUSE 40
END DEFine Say
DEFine PROCedure Put(name$, body$)
  f = OPEN(name$, "WRITE")
  WRITE f, body$
  CLOSE f
END DEFine Put
TRAP RMDIR "FFS:/gtdemo" FORCE
r = 0
Say r, 7, "FILES: sandbox FFS:/gtdemo"
r = r + 1
Put "FFS:/gtdemo/a1.txt", "alpha one"
Put "FFS:/gtdemo/a2.txt", "alpha two"
Put "FFS:/gtdemo/b1.txt", "bravo one"
Say r, 7, "wrote a1 a2 b1"
r = r + 1
COPY "FFS:/gtdemo/a*.txt" TO "FFS:/gtdemo/copy/"
Say r, 6, "COPY a*.txt TO copy/"
r = r + 1
TRAP COPY "FFS:/gtdemo/a1.txt" TO "FFS:/gtdemo/copy/a1.txt"
Say r, 2, "again, no FORCE: err " + STR$(ERR)
r = r + 1
COPY "FFS:/gtdemo/a1.txt" TO "FFS:/gtdemo/copy/a1.txt" FORCE
Say r, 6, "COPY ... FORCE overwrites"
r = r + 1
MOVE "FFS:/gtdemo/b1.txt" TO "FFS:/gtdemo/copy/"
Say r, 6, "MOVE b1.txt TO copy/"
r = r + 1
IF CAPABILITY("sdc") = 1 THEN
  MKDIR "SDC:/gtdemo"
  COPY "FFS:/gtdemo/copy/*.txt" TO "SDC:/gtdemo/" FORCE
  Say r, 6, "COPY FFS: TO SDC: (3 files)"
  r = r + 1
  MOVE "SDC:/gtdemo/b1.txt" TO "FFS:/gtdemo/" FORCE
  Say r, 6, "MOVE SDC: TO FFS:"
  r = r + 1
  RMDIR "SDC:/gtdemo" FORCE
  Say r, 6, "RMDIR SDC:/gtdemo FORCE"
  r = r + 1
ELSE
  Say r, 3, "no SD card: SDC: steps skipped"
  r = r + 1
END IF
DELETE "FFS:/gtdemo/copy/a*.txt" FORCE
Say r, 6, "DELETE wildcard FORCE"
r = r + 1
RMDIR "FFS:/gtdemo" FORCE
Say r, 5, "RMDIR FORCE: sandbox clean"
PAUSE 100000
