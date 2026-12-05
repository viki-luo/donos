# Device execution and feedback contract

Device receipts and feedback belong to the object, not the base. A brain reads them with `object_device_status()`; a successful `base_apply()` only means the object accepted the command.

## Receipts and feedback

- `command_sequence` increments when a command is accepted and refuses new commands at its maximum instead of wrapping. A refused command does not change the current receipt.
- Each new command starts `PENDING`. Execution reports driver acceptance, driver failure, an invalid reference chain, or a missing write callback. Driver acceptance is not physical completion. `dispatch_at_ns` is the execution check instant and may be set even when no driver is called.
- `sample_valid` means the current device has produced at least one complete successful sample. The latest attempt result and the last success time are separate. Failed samples retain historical values and do not advance the success time.
- `object_feedback_fresh(w, now, max_age)` requires a current device, a successful latest attempt, a query time not earlier than the sample, and a sample age within the limit. Time follows the monotonic `object_run()` clock.
- Replacing or detaching a device invalidates receipts and feedback while preserving the object's command sequence. Old values remain readable and must not be used to claim the replacement device is still.
- The reference speed and position loops accept samples aged at most two control periods. A failed or stale latest sample suppresses new corrective commands; it does not revoke motion the driver already accepted. The monitor uses two object periods, observes only, and never commands.

## Timed sampling and migration

`motion_device_ops_t` gains optional `sample_at(ctx, now_ns, out)`, preferred over the older `sample(ctx, out)`. Existing devices should use designated initializers; a stack structure that initializes only the old members must zero the new one first. The legacy callback remains supported, and its success time is the execution-layer call instant, not a hardware sensor timestamp.

Wheel and joint adapters use the timed entry point. The first encoder reading only establishes the count and time baseline and returns failure instead of publishing an unknown speed. Later speeds use the actual interval between successful samples. Repeated or backward time, failed reads, and conversion overflow commit no new baseline. Wheel position accumulates from the first reading after attach, and reverse travel subtracts distance. Joint angles remain expressed as an orientation quaternion.

The time argument suits synchronous sampling. Asynchronous devices must ensure a successful callback publishes a sample consistent with that instant; this interface does not prove hardware acquisition time for cached data.

## D-01: timed motion (implemented, object-side)

Timed motion lives on the object side (`object_timed_start/status/cancel`); the base stores no countdown and gains no stop primitive. `duration_ns` keeps its meaning as the command acceptance window and is never reinterpreted as run time.

Semantics (each verified by `tests/host/test_timed.c`):

1. The task binds to the current accepted command sequence; the run starts at the first driver-**accepted** motion dispatch. Earlier failed dispatches or broken frames never start the clock.
2. The deadline is computed at that start; if the addition would overflow, the task is interrupted (`INTERRUPTED / E_DEADLINE_OVERFLOW`), the receipt records `BLOCKED_TIMED`, and non-zero motion never reaches the driver.
3. At expiry the next execution opportunity rewrites the command to zero and requests dispatch; "expired", "zero requested" and "driver accepted" are recorded separately. Driver refusal of zero never advances to accepted.
4. Only after driver-accepted zero, with fresh independent feedback meeting a brain-chosen speed threshold and hold duration (`object_stop_rule_t`), is "feedback-confirmed stop" recorded. A feedback gap resets the hold; it must elapse again after recovery.
5. A new command (`E_REPLACED`), device replacement (`E_DEVICE`), broken chain (`E_FRAME`) or missing write callback (`E_NO_CALLBACK`) interrupts the task; the old task is never handed to a new command or device.
6. Mutation gate: `make check-timed-motion` runs `tools/falsify-timed-motion.sh`, where eight defects (detached sequence, failed zero counted as accepted, stale feedback confirming stop, device change without interruption, overflowing deadline continuing, broken chain continuing, replacement without interruption, lost baseline) must each turn the suite red.

Bench evidence: `tools/bench_log.py` validates a real JSONL bench log for ordering, receipts and stop-confirmation relations (`--self-test` runs inside `make check-bench-log`); `--expect` requires a chosen scenario to appear in the log. It performs structural validation only and never manufactures hardware evidence; physical stopping latency still requires a real bench recording, and passing software gates does not establish unattended operation on real hardware.
