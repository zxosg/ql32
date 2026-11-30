# ADR-003: Language-first evolution

**Status:** Accepted direction
**Date:** 30 November 2026
**Source:** QL32 vs SuperBASIC repository review and follow-up decisions

## Decision

QL/32 prioritizes a clean, flexible and usable language. VM and storage
efficiency work follows and implements the language contract; it must not
change observable BASIC behavior.

1. Language changes are specified (ADR plus QL32-LANG update) before VM
   refactoring that depends on them.
2. Each change is labelled **SMSQ/E-compatible** (requires a primary reference
   and a conformance test) or **QL/32-specific**, per ADR-002.
3. Each pull request changes language syntax/semantics or VM internals, not
   both, and includes tests. Linux build and tests pass before embedded
   integration.
4. Embedded verification uses the `esp32_2432s028_spiffs` profile.
5. Before the VM phase, record a baseline: peak heap, bytes per call frame and
   instructions per second on a call-heavy benchmark.

## Consequences

The roadmap in `docs/roadmap/language-evolution.md` tracks sequencing.
Irreversible decisions get their own ADR; progress does not.
