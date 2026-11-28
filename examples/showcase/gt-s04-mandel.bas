REM Scene 4 tile: coarse Mandelbrot that zooms, 4x4 pixel blocks.
INCLUDE "gt-layout.bas"
w = TileW()
h = TileH()
WINDOW 0, 0, w, h
GUPDATE 0
PAPER 0
CLS
bw = INT(w / 4)
bh = INT(h / 4)
zoom = 1
REPeat show
  FOR by = 0 TO bh - 1
    FOR bx = 0 TO bw - 1
      cx = (bx - bw / 2) / (bw / 3 * zoom) - 0.75
      cy = (by - bh / 2) / (bh / 2 * zoom)
      zx = 0
      zy = 0
      n = 0
      FOR it = 1 TO 14
        IF zx * zx + zy * zy <= 4 THEN
          tmp = zx * zx - zy * zy + cx
          zy = 2 * zx * zy + cy
          zx = tmp
          n = n + 1
        END IF
      END FOR it
      INK 0
      IF n < 14 THEN INK 1 + n MOD 7
      RECT bx * 4, by * 4, 4, 4, 1
    END FOR bx
    GUPDATE
  END FOR by
  zoom = zoom * 1.6
  IF zoom > 12 THEN zoom = 1
END REPeat show
