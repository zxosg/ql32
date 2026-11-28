# Dirty-rectangle GUPDATE (design note)

**Finding.** Region presentation already existed (`presentRegion`, `FramePresenter::presentRowsRegion`, coalescing). The 52 ms floor came from `GUPDATE`: with updates off, drawing was not recorded, so the explicit `GUPDATE` repainted the whole screen.

**Design.** Automatic, no new API. While `GUPDATE 0` is active, `WindowedService` records the union of changed screen rectangles (`offDirty_`) and a "needs full frame" flag (`offNeedsFull_`, set by full-frame `present()` requests such as rotation or resize). `GUPDATE` (or leaving off mode) presents that union through the existing region path, or the full frame when flagged, then clears the state. With nothing changed it presents nothing. A single bounding rectangle is used rather than a tile map: RAM cost is 20 bytes, and scrolling or full-width changes degrade to the old cost.

**Semantics.** Programs that never use `GUPDATE 0` are unchanged. Programs using it see the same pixels on screen; system UI, console and debug overlay damage is now kept until the next `GUPDATE` instead of being lost.

**Measured (CYD, 320x240 ILI9341).** 16x16 change plus `GUPDATE`: 55 ms -> 3 ms per frame. Full 320x180 change: 55 ms -> 41 ms. SPI DMA was not attempted.
