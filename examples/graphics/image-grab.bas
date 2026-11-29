10 REM GGRAB / SAVEIMAGE / masked BLIT demo
20 CLS
30 INK 2 : CIRCLE 16,16,10,1
40 sprite% = GGRAB(4,4,25,25)
50 key% = IMAGEPIXEL(sprite%,0,0) : mask% = MASKFROM(sprite%, key%)
60 CLS
70 INK 4 : RECT 0,0,GWIDTH(),GHEIGHT(),1
80 BLIT MASK mask%, sprite%, 40, 20
90 BLIT sprite%, 80, 20, key%
100 SAVEIMAGE sprite%, "FFS:sprite.qimg" FORCE
110 UNLOADIMAGE sprite%
120 s2% = LOADIMAGE("FFS:sprite.qimg")
130 BLIT s2%, 120, 20, 0
140 PRINT #0,IMAGEWIDTH(s2%);"x";IMAGEHEIGHT(s2%)
