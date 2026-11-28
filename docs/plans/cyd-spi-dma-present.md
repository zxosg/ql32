# CYD present: SPI clock and DMA

## Step 1 (done): 80 MHz write clock
`display.begin(80000000)` in `src/platform/esp32_cyd/main.cpp`. Measured with the 150-frame
parallax script on the CYD: 55 -> 46 ms/frame (full 320x180 present about 39 -> 30 ms).
Less than 2x because row conversion (4-bit index to RGB565) is CPU bound, not wire bound.
A full Grand Tour ended at THE END with free 104940 -> 105512; golden 16/16; no corruption seen.
The Tenstar uses a different driver and is unchanged.

## Step 2 (design only, not implemented): DMA overlap
Idea: convert rows into two small DMA buffers (ping-pong) and let the SPI peripheral send one
while the CPU converts the next, overlapping conversion with wire time (about 30 ms -> about the
larger of the two, maybe 18 ms). Present remains synchronous with respect to the script
(overlap is inside one present), so semantics do not change.

RAM: two DMA-capable internal buffers of one row batch each, e.g. 2 x 8 rows x 320 x 2 B = 10 KB
(2 x 4 rows = 5 KB). Against about 100 KB free and a largest block of about 35-74 KB this is
affordable only if allocated once at boot, before fragmentation. Risks: Arduino `SPIClass`
has no async API; needs `spi_device_queue_trans` (ESP-IDF) alongside the Arduino bus used for
touch and SD sharing. Estimated 6-10 h with hardware gates. Overlapping with script execution
(true async present) would also need tear/double-buffer handling and is not recommended.
