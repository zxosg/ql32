# MOD playback roadmap

Baseline: four-channel `M.K.` ProTracker files up to 512 KiB, PSRAM-equipped
Olimex targets, mono mix, a subset of effects
([QL32-LANG-001](../specification/QL32-LANG-001.md), `MUSIC PLAY`). All items
are QL/32-specific and `planned`; none is a commitment.

| # | Item | Notes |
|---|------|-------|
| 1 | ProTracker effects: arpeggio (0xy), portamento (1xy/2xy/3xy), vibrato (4xy), volume slide (Axy) and their combinations | Most real tracks use them; currently ignored. Per-tick state in `ModSource`. |
| 2 | `Exy` extended effects: fine slides, retrigger, note cut/delay, pattern loop, finetune, fine volume | Pattern loop (E6x) affects end-of-song detection. |
| 3 | Other module signatures: `4CHN`, `FLT4`, `M!K!` (four channels); 6/8-channel (`6CHN`, `8CHN`) as a later step | Needs a channel-count field in the decoder. |
| 4 | Panning / stereo output (classic Amiga LRRL) | Only if the target DAC and mixer expose stereo. |
| 5 | Mixer headroom and soft limiting | Four full-scale voices sum to the int16 limit; loud tracks (e.g. Technological) peak near ±11000. |
| 6 | Files above 512 KiB: stream sample data from storage instead of holding the whole file in PSRAM | Needs a prefetcher like the VTX path. |
| 7 | Compressed modules (`.mdz` zip containers in `examples/music/mod`) | Needs a bounded inflate step in the load job. |
| 8 | Looping policy: optional `MUSIC` loop flag, and end detection when a backward `Bxx` jump repeats forever | Today a backward jump keeps `STATE()` at 1 indefinitely. |
| 9 | Non-PSRAM targets (CYD, VGA32) | Needs a chunked or lower-rate decode design; out of scope for the first version. |
| 10 | Sample-accurate `MUSIC LEN()` | Requires a dry-run pass over the order list; returns 0 today. |
| 11 | Test and device coverage | Linux test for the Olimex load path (ownership, one-load-at-a-time) via a fake service; `MODPROFILE` timing on a tenstar S3 board; conformance against a reference tracker for each added effect. |

## Per-item definition of done

- Spec updated (`MUSIC PLAY` and readback sections).
- Decoder tests in `tests/music_tests.cpp`; Linux build and tests pass.
- Checked on an Olimex PSRAM board with real tracks, with no late audio blocks.
