REM Scene 7: file I/O from a program. COPY/MOVE/DELETE/RMDIR are shell-only, so they are listed, not run.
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
Say 0, 7, "FILES: program I/O"
f = OPEN("FFS:/gtdemo.txt", "WRITE")
WRITE f, "line one"
WRITE f, "line two"
CLOSE f
Say 1, 7, "wrote FFS:/gtdemo.txt"
f = OPEN("FFS:/gtdemo.txt", "READ")
n = 0
REPeat rd
  IF EOF(f) THEN EXIT rd
  l$ = READ$(f)
  n = n + 1
  Say 1 + n, 6, "read: " + l$
END REPeat rd
CLOSE f
Say 5, 5, "Shell commands (type at the prompt):"
Say 6, 3, "COPY a* TO dir/  MOVE a TO b"
Say 7, 3, "DELETE w* FORCE  RMDIR d FORCE"
PAUSE 100000
