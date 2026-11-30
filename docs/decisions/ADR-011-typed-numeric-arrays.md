# ADR-011: Typed numeric arrays

Status: accepted (roadmap item 8). Scope: QL/32-specific, internal; no language change.

## Context

Every numeric array stored `double` elements, so a `%` (Int32) array cost 8 bytes per element although its values are always integers in the Int32 range. On a CYD without PSRAM that doubles the cost of integer buffers.

## Decision

`RuntimeArray` keeps one of three element stores, chosen at `DIM`/`LOCal` from the name suffix:

| Declaration | Storage | Bytes/element |
| --- | --- | --- |
| `a%(n)` | `std::int32_t` | 4 |
| `a(n)` | `double` | 8 |
| `a$(n)` | `std::string` | unchanged |

Reads convert to `double` at the VM boundary. Writes were already range- and integer-checked (`Int32 array element out of range`), so BASIC-visible behaviour is identical. The `DIM` memory-fragmentation guard uses 4 bytes for `%` arrays.

## Not done

- Float32 storage for arrays under `OPTION` single precision. Values are quantised to float, so it would be lossless, but storage would then depend on a program option and complicate array parameters. Revisit if memory pressure demands it.

## Measurement

`DIM a%(900000)` filled in a loop, Release, Linux: peak RSS 12.5 MB to 9.1 MB (element payload 7.2 MB to 3.6 MB). Run time unchanged (0.22 s vs 0.21 s).

## Tests

`testIntegerArrayStorage` checks 4-byte storage, Int32 extremes, and the range and integer errors.
