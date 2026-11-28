# Cheap improvement candidates

Analysis only, from `origin/main` (2026-11-28), `docs/notes/showcase-language-gaps.md`
(rows 1-26 and the ranked summary), the Grand Tour phase 3-6 results and a read of the
builtin tables. Effort is in hours of work including tests and docs. "Cheap" means at most
about half a day and low risk. Items marked "verify" were taken from the gap log and not
re-reproduced for this note.

## Ranked list

| # | Candidate | Files | Effort | Risk | Benefit | HW? | Cheap | Recommendation |
|---|-----------|-------|--------|------|---------|-----|-------|----------------|
| 1 | `ABS`, `SGN` (and `ATN`/`SQR` aliases if missing). `ABS` is absent from `builtinFunctions`. | `src/language/interpreter.cpp` (name list, lexer exclusion list, `builtinSignature`), `src/vm/interpreter.cpp`, spec, reference, test | 1-2 | Low | High: the most commonly expected BASIC function; `v*v` workarounds in demos | No | Yes | Do first. Keep it usable as a variable name when not followed by `(`, as with `MIN`/`MAX`. |
| 2 | MUSIC readback functions inside expressions (`MUSIC.POS` etc. fail in larger expressions; verify). | compiler expression path for dotted/`MUSIC` builtins; test in `runtime_tests` | 2-4 | Low-medium | High: dirplayer and showcase need temp variables | No (host fake music) | Yes | Do. Add the failing expression test first, then make the parser treat `MUSIC STATE()` etc. as ordinary primary expressions. |
| 3 | Reserved-name diagnostics for `ti$`, `ln`, `ps`: name the word, as already done for `STEP`. | `src/language/interpreter.cpp` error sites ("expected assignment or PRINT", "function call must be used as a value") | 2-3 | Low | Medium: saves device round trips | No | Yes | Do. Reuse the existing "'STEP' is a reserved word" message path; extend to builtin function names used as assignment targets. |
| 4 | Reported line numbers are x10 (e.g. "line 690" for line 69; verify where the multiplication happens, likely internal line steps). | compiler/lexer line bookkeeping, error formatting | 2-4 | Medium: touches every error message and any test matching text | Medium-high: every debug cycle | No | Yes, with care | Do after 1-3. Fix at the formatting site only; do not change stored line IDs. |
| 5 | Tenstar `data/boards/ql32_tenstar_esp32s3/ql32.inc` drift: about 30 CONST lines differ from the root `ql32.inc` (for example `KCapability*`, the `KKey*` set). | board `ql32.inc`, new host test | 1-2 | Low | Medium: programs including `ql32.inc` can fail on Tenstar | No | Yes | Do. Either generate the board file from the root one or add a ctest that fails when a shared CONST is missing or differs. Prefer the test: it is permanent. |
| 6 | Dirty-rectangle `GUPDATE x,y,w,h` (partial present). Full frame takes about 52 ms on the CYD, capping animation at about 10 fps. | display driver present path, platform-neutral rect interface, `GUPDATE` statement, spec | 8-16 | Medium | High for every animated scene | Yes (CYD) | No | Schedule separately. The portable API (optional rect arguments, full frame default) can be done on host first. |
| 7 | Odd-pixel 4-bit `GCOPY` shifts still use the per-pixel path (about 6 ms per 320x60 strip). | graphics blit code | 4-8 | Medium (bit packing) | Medium | Yes to measure | No | Defer until the present cost (6) is solved; gain is smaller than the dirty-rect work. |
| 8 | Smaller music buffers or lazy canvas free: 320x180 canvas plus music leaves about 5K largest block (`failedalloc=1`). | music service buffers, canvas allocation | 6-12 | Medium | Medium-high on CYD | Yes | No | Measure first (heap stats already exist), then shrink buffers. Owned by the board-test session. |
| 9 | Heap fragmentation after killing task canvases (gap 17). | allocator or fixed canvas pool | 16+ | High | High | Yes | No | Not cheap. Owned by the board-test session; mitigate by allocating large canvases first (already done in the tour). |
| 10 | Foreground program blocks the REPL (uploads and `@SCREEN` while a program runs; `@SCREEN` already works per gap 11). | session/serial routing | 4-8 | Medium | Low-medium | Yes | No | Only the upload case remains; defer. |
| 11 | Stale open PRs: #1-#8 and #34 were named in the request. Only #96, #98 and #100 showed as open in the last listing. | GitHub | 0.5 | None | Low (hygiene) | No | Yes | Re-list with `gh pr list --state all`; close or rebase what is still open. Not verified for #1-#8 and #34. |
| 12 | Other builtin gaps worth a look: `LEN` of numbers, `STRING$`-style repeat (`REPT$` exists), `PI` constant, `MOD` as function, `ROUND`/`FIX`. Verify against the reference before adding; some may already exist as operators. | same four places as item 1 | 1-2 each | Low | Low-medium | No | Yes | Batch with item 1 only if users ask. |

## Suggested order for the cheap set

1. `ABS`/`SGN` (1-2 h).
2. MUSIC functions in expressions (2-4 h).
3. Reserved-name diagnostics (2-3 h).
4. Tenstar `ql32.inc` drift test and fix (1-2 h).
5. Real line numbers in errors (2-4 h).
6. PR hygiene (0.5 h).

Total about one to one and a half days as small, separate PRs. All are host-testable and
need no board time. Each needs host plus sanitized ctest and the three pio builds.

## Not cheap, plan separately

Dirty-rect `GUPDATE` (6) is the biggest benefit. Items 7 to 10 depend on board measurements
and are owned by the board-test session; do not start them from this list.

## Notes on `ABS` implementation

Builtin functions must be registered in three places in `src/language/interpreter.cpp`
(the name list, the lexer exclusion list that keeps names usable as variables, and
`builtinSignature`) plus the VM handler. Reuse the `INT` one-argument numeric path.
