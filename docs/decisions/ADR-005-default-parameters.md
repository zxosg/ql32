# ADR-005: Default procedure parameters

**Status:** Accepted; implemented
**Date:** 30 November 2026
**Label:** QL/32-specific (SMSQ/E uses `PARSTAT`, which is not implemented)

## Decision

Trailing parameters of `DEFine PROCedure`/`FuNction` may declare a literal
default: `name[%|$] = literal`. A number (optionally negative) for numeric
parameters, a string for `$` parameters. Parameters after the first default
must also have defaults. Callers may omit defaulted arguments; passing more
arguments than parameters, or fewer than the required ones, is a compile error.

## Implementation

Defaults are applied in the callee by a prologue (`DefaultParam` jumps over a
`Push`/`Store` when the argument was passed), so call sites, array-argument
handling and compact encoding are unchanged. Unpassed parameters start as
`0` or `""`. Only literal defaults are supported; expressions and constants
may be considered later.

## Consequences

Array parameters cannot have defaults. Default values are visible in
`LIST PROC` signatures because they come from source text.
