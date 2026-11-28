REM Scene 4 tile: live memory and uptime read-out from a fourth task.
INCLUDE "gt-layout.bas"
w = TileW()
h = TileH()
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
INK 7
n = 0
REPeat show
  CLS
  GFONT 1, 0
  TEXT 6, 8, "4 TASKS, 1 SCREEN"
  TEXT 6, 28, "free    " + STR$(INT(FREE(0) / 1024)) + "K"
  TEXT 6, 40, "largest " + STR$(INT(FREE(1) / 1024)) + "K"
  TEXT 6, 52, "frames  " + STR$(n)
  n = n + 1
  GUPDATE
  PAUSE 25
END REPeat show
