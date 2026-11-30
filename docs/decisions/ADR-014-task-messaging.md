# ADR-014: Task messaging

Status: Accepted. QL/32-specific; no SMSQ/E compatibility claim.

## Decision

Each task has a mailbox owned by its session. `MSGSEND taskId, message$` posts
to another active task; `MSGRECV$()` pops the oldest message (`""` when empty);
`MSGCOUNT()` returns the queue length; `MYTASK()` returns the caller's ID so it
can be sent as a reply address.

Limits: 16 messages per mailbox, 255 characters per message. A full mailbox,
an overlong message or a missing/finished target raises an error that `TRAP`
can catch.

## Rationale

Sessions share no state by design (see the architecture rules), and `ARG$()`
only passes data at start. Bounded copy-in/copy-out messages keep isolation,
cap memory per task (about 4 KB worst case) and need no new scheduler state.
Receiving never blocks, matching the rule that nothing may stall the
scheduler; programs poll with `MSGCOUNT()` and `PAUSE`.

## Deferred

Blocking receive with timeout, and broadcast or named channels. A message
queued to a task that ends is discarded with it.

## Implementation

`TaskControlService::sendMessage` (default false) is implemented by the
scheduler, which posts to the target interpreter's mailbox. Platform adapters
need no change.
