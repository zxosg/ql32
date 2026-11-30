# ADR-012: Include-once

Status: accepted (roadmap item 9, first half). Scope: QL/32-specific.

## Context

`INCLUDE` was pure textual expansion. Two libraries that both include a shared file (including `ql32.inc`) produced duplicate `CONST`/`DEFine` errors, so libraries could not declare their own dependencies.

## Decision

The preprocessor records every normalized path it has expanded in the current module. A later `INCLUDE` of the same path is skipped. Cycles are still reported as errors (checked first). The initial source file counts as already included.

Every program that was valid before still behaves the same: including a file twice previously failed whenever it held a `CONST` or definition. Only a file with no such content (for example comments) now yields no repeated text.

## Not done: library-local data

Library-private globals or constants need a module scope that `CONST`, globals and `DEFine` do not have today (all names are module- or session-global). That is a language-scope decision with name-resolution and debugger impact, so it stays on the roadmap and is not part of this change.

## Tests

`testIncludeOnce` (tests/include_tests.cpp): diamond, `./` spelling and repeated top-level includes of one file with a `CONST` and a function.
