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

## D-01: timed-motion contract (agreed, not implemented)

`duration_ns` keeps its meaning as the command acceptance window and is never reinterpreted as run time.

A later timed-motion extension lives on the object side:

1. The run starts at the execution instant when the driver first accepts the new command; reject the request when the deadline would overflow.
2. The object or device stores the deadline. The base stores no countdown and gains no stop primitive.
3. At expiry, request zero velocity at the next execution opportunity and record "expired", "zero requested" and "driver accepted" separately. A missing driver cannot be reported as stopped. Worst-case lateness is bounded by the execution period and driver latency.
4. Only fresh, valid independent feedback meeting a brain-chosen speed threshold for a brain-chosen duration may report "feedback-confirmed stop". Driver acceptance of zero is not rest.
5. A new command replaces the old command and its old deadline; associate deadlines by command sequence. Device replacement and a broken chain must report interruption and must not hand the old task to a new device.
6. Tests must separately cover failed first dispatch, delayed acceptance, deadline overflow, missed samples, driver refusal of zero, feedback loss and task replacement. Physical stopping latency requires a real bench recording.

This round defines the contract only and provides no timed execution API. Software tests and QEMU do not establish unattended operation on real hardware.
