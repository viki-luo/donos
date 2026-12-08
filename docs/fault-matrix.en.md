# DONos fault and evidence matrix

This matrix defines how faults are detected, reported and recovered, and which conclusions are forbidden. Test IDs are stable references for later implementation; **unimplemented tests must not be reported as passing.**

Evidence grades: E1 = reviewable measured logs; E2 = an automated gate that can be made red with a mutant; E3 = code/design argument only. QEMU is not physical hardware, and a fake host driver is not a physical device.

## 1. Brain and authority

| Test ID | Scenario | Required observation | Forbidden conclusion | Minimum evidence |
|---|---|---|---|---|
| FM-BRAIN-EXIT-01 | Brain exits after commanding an object | Future IPC authority revoked while the object continues its accepted command | Brain exit means object stopped | E1+E2 |
| FM-BRAIN-READONLY-01 | A principal with only READ attempts motion | Returns `E_PERMISSION`; reads still work | Read-only implies writable | E1+E2 |
| FM-BRAIN-REVOKE-01 | Revoke a principal's previously granted `APPLY` capability | Later commands return `E_PERMISSION`; reads still work | A live wire means universal access | E1+E2 |
| FM-BRAIN-REPLACEMENT-01 | A new brain takes over a moving object | Reads object state directly; first cycle only schedules, no double integration | State is migrated from the old brain | E1+E2 |
| FM-BRAIN-INSTALL-FAIL-01 | Invalid controller parameters or frame | Install fails while the old controller and object state remain intact | A failed install may remove the old controller | E1+E2 |
| FM-BRAIN-CRASH-01 | User brain accesses an invalid address | User context exits in a controlled way; kernel and other objects continue | A user fault can corrupt the kernel | E1+E2 |

## 2. Driver and feedback

| Test ID | Scenario | Required observation | Forbidden conclusion | Minimum evidence |
|---|---|---|---|---|
| FM-DRIVER-REFUSE-01 | `set_velocity` returns failure | Receipt `FAILED`; monitor distinguishes dispatch failure from motion drift | Driver refusal means stall or rest | E1+E2 |
| FM-DRIVER-TIMEOUT-01 | Driver never replies | `TIMEOUT` is reported and other objects continue | Timeout means zero accepted or stopped | E1+E2 |
| FM-DRIVER-LATE-REPLY-01 | Reply arrives after timeout | Old reply is discarded by sequence/device generation | A late reply proves the current command | E1+E2 |
| FM-DRIVER-RESTART-01 | Driver exits and restarts | Feedback and timed tasks invalidated; sampling baseline rebuilt | Inherit old feedback or stop confirmation | E1+E2 |
| FM-ENCODER-LOSS-01 | Driver online, encoder fails | Historical value retained, feedback stale, closed-loop correction stops | Historical value means current zero speed | E1+E2 |
| FM-POSE-INVALID-01 | Device reports a non-unit quaternion | Whole sample fails; old value and success time preserved | Invalid pose can rotate vectors | E1+E2 |

## 3. Frames and motion semantics

| Test ID | Scenario | Required observation | Forbidden conclusion | Minimum evidence |
|---|---|---|---|---|
| FM-FRAME-BROKEN-01 | Direct parent online, ancestor removed | Old-frame dispatch suppressed while independent sampling continues | Old world coordinates remain correct | E1+E2 |
| FM-FRAME-CYCLE-01 | Reference chain forms a cycle | Cycle reported; no repeated traversal or integration | A cycle is merely excessive depth | E1+E2 |
| FM-COMMAND-WINDOW-01 | Event accepted inside its window and runs later | Motion continues until a new command or local task policy | Window expiry automatically stops motion | E1+E2 |
| FM-TIMED-ZERO-REFUSED-01 | Driver refuses zero after task expiry | Request and failure recorded; stop remains unconfirmed | Refusal means stopped | E1+E2 |
| FM-TIMED-FEEDBACK-LOSS-01 | Zero accepted, then feedback lost | Confirmation pauses and the hold restarts after recovery | Historical zero confirms rest | E1+E2 |
| FM-TIMED-REPLACEMENT-01 | New command or device replaces the old task | Old task interrupted and cannot affect the replacement | Old deadline controls the new task | E1+E2 |

## 4. Kernel mechanisms and lifecycle

| Test ID | Scenario | Required observation | Forbidden conclusion | Minimum evidence |
|---|---|---|---|---|
| FM-IPC-FULL-01 | Endpoint queue reaches capacity | `E_AGAIN`, no message loss, no sequence advance | A full queue may overwrite old messages | E1+E2 |
| FM-IPC-POINTER-01 | User supplies a kernel or unmapped address | Syscall refused and kernel continues | User pointers may be dereferenced directly | E1+E2 |
| FM-CONTEXT-RECYCLE-01 | New context created after an exit | Old context/endpoint handles remain dead | Old references may hit the new context | E1+E2 |
| FM-ADDRESS-SPACE-01 | User accesses another address space | Fault is contained and the target is unchanged | User page tables expose the kernel | E1+E2 |
| FM-TIME-WRAP-01 | Time approaches comparison wrap | No early wake, permanent sleep or negative feedback age | Wrap is treated as time regression | E1+E2 |
| FM-RESOURCE-LEAK-01 | Repeatedly create/exit brains and drivers | Page tables, stacks, endpoints and capabilities reclaimed | Exit without cleanup is sustainable | E1+E2 |

## 5. Mutation requirements

Every mechanism needs at least one rejected implementation:

- Skip authority checks or revocation.
- Reuse an old context generation directly.
- Allow user access to kernel pages or execution from data pages.
- Overwrite messages on a full queue or consume twice after a wake.
- Treat timeout as acceptance or driver refusal as rest.
- Accept late replies or inherit old feedback.
- Use raw comparison at time wrap instead of the specified algorithm.

A mutant crash, segmentation fault or failing assertion is acceptable rejection evidence; the normal implementation must pass in full. Deleting a failing assertion is not a pass.

## 6. Current status and evidence map (as of this commit)

Items marked tested are rerunnable via `make check-all`; pending items must not be cited as passing.

| Test ID | Status | Evidence |
|---|---|---|
| FM-DRIVER-REFUSE-01 | tested | tests/host/test_device.c::device refuse; E1+E2 |
| FM-DRIVER-TIMEOUT-01 | pending | needs request/reply driver model and TIMEOUT receipt |
| FM-DRIVER-LATE-REPLY-01 | pending | dependent on request sequence/generation discard |
| FM-DRIVER-RESTART-01 | partial (replacement invalidation covered: tests/host/test_audit.c::stop-confirmation; restart baseline rebuild pending) | E1+E2 |
| FM-ENCODER-LOSS-01 | tested | tests/host/test_device.c / test_wheel.c; E1+E2 |
| FM-POSE-INVALID-01 | tested | tests/host/test_audit.c::pose; E1+E2 |
| FM-FRAME-BROKEN-01 | tested | tests/host/test_device.c (broken frame suppresses dispatch); E1+E2 |
| FM-FRAME-CYCLE-01 | tested | base/verify / tests/host/test_chains.c (cycle rejected); E1+E2 |
| FM-COMMAND-WINDOW-01 | tested | base/verify self-test: acceptance window; E1 |
| FM-TIMED-ZERO-REFUSED-01 | tested | tests/host/test_timed.c + tools/falsify-timed-motion.sh; E1+E2 |
| FM-TIMED-FEEDBACK-LOSS-01 | tested | tests/host/test_timed.c + falsify; E1+E2 |
| FM-TIMED-REPLACEMENT-01 | tested | tests/host/test_timed.c + tests/host/test_audit.c; E1+E2 |
| FM-BRAIN-REPLACEMENT-01 | tested (host) | tests/host/test_handover.c + tools/falsify-p1-handover.sh; E1+E2 |
| FM-BRAIN-INSTALL-FAIL-01 | tested (host) | tests/host/test_handover.c; E1+E2 |
| FM-BRAIN-EXIT-01 / FM-BRAIN-READONLY-01 / FM-BRAIN-REVOKE-01 / FM-BRAIN-CRASH-01 | pending | require kernel context, capabilities, user mode |
| FM-IPC-FULL-01 / FM-IPC-POINTER-01 | pending | require endpoints and checked copy-in/out |
| FM-CONTEXT-RECYCLE-01 / FM-ADDRESS-SPACE-01 / FM-RESOURCE-LEAK-01 | pending | require contexts, address spaces and teardown |
| FM-TIME-WRAP-01 | partial (some wrap paths in tests) | tests/host/test_timed.c; full wrap needs PR-02 timers |

ABI layout and pure validation have automated evidence (`make check-abi`); pointer isolation, authority and isolation are runtime acceptance requiring PR-02 QEMU proof.

## 7. Real-hardware supplement

Mechanism tests do not prove physical behavior. A real bench must separately cover normal motion, stall, driver refusal, encoder loss, broken frames, hot-plug, timed stop, brain recovery, long runs and stopping latency, with hardware, firmware commit, wiring, parameters and raw logs. Unexecuted bench items remain explicitly unverified.
