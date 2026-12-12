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

## 6. Status, ownership and evidence map (as of this commit)

Statuses: `tested` (rerunnable via `make check-all`, every cited assertion verified in source), `partial`, `pending`, `hardware`. Evidence grades follow the definitions above; **E2 is claimed only where a committed mutation script exists**. A dangling citation in the previous revision (`tests/host/test_chains.c`, which does not exist) is corrected to the real locations.

### 6.1 Status and evidence

| Test ID | Status | Current evidence | Target evidence | How to run / key assertions |
|---|---|---|---|---|
| FM-DRIVER-REFUSE-01 | tested | E1 (host) | E1+E2 | `make host-test`: test_device.c "driver failure is visible while feedback still succeeds", "the monitor distinguishes driver failure from feedback loss" |
| FM-DRIVER-TIMEOUT-01 | pending | none | E1+E2 | Planned: request/reply driver model with a `TIMEOUT` receipt (C-05) |
| FM-DRIVER-LATE-REPLY-01 | pending | none | E1+E2 | Planned: discard late replies by request sequence/device generation (C-05) |
| FM-DRIVER-RESTART-01 | partial | E1+E2 (replacement path) | E1+E2 (restart path) | Covered: test_device.c "replacing a device clears feedback and receipts", "a reused slot does not inherit the previous device" + test_audit.c "the old stop confirmation does not survive the device change" + mutant `stop-timestamp-kept`; pending: sampling-baseline rebuild after a driver restart |
| FM-ENCODER-LOSS-01 | tested | E1 (host) | E1+E2 | `make host-test`: test_device.c "failed feedback retains its timestamp but is not fresh", "missing feedback is not reported as current drift", "a failed sample keeps the last measured value" |
| FM-POSE-INVALID-01 | tested | E1+E2 | E1+E2 | `make check-audit-fixes`: test_audit.c "a non-unit pose is not accepted as feedback" + mutant `pose-unvalidated` |
| FM-FRAME-BROKEN-01 | tested | E1+E2 | E1+E2 | test_device.c "a broken ancestor suppresses stale device commands", "blocked dispatch is distinct from driver failure" + mutant `broken-frame-continues` (falsify-timed-motion.sh) |
| FM-FRAME-CYCLE-01 | tested | E1 (target+host) | E1+E2 | Target self-test base/verify.c "a two-object cycle reports CYCLE"; host monitor/monitor_verify.c "a cycle is reported as RESOLVE, not silently ignored"; mutation script pending |
| FM-COMMAND-WINDOW-01 | tested | E1 (target+host) | E1+E2 | base/verify.c "R2 the object keeps stepping after the window has passed", "an event exactly at its deadline is still accepted", "an event issued in the future is rejected", "a zero-length window is rejected", "a window that wraps the clock counter is rejected"; host test_abi.c mirrors the semantics structurally; an object-level window mutant is pending |
| FM-TIMED-ZERO-REFUSED-01 | tested | E1+E2 | E1+E2 | `make check-timed-motion`: test_timed.c "driver refusal of zero is not reported as accepted or stopped" + mutant `accept-failed-zero` |
| FM-TIMED-FEEDBACK-LOSS-01 | tested | E1+E2 | E1+E2 | test_timed.c "a failed sample resets the quiet hold", "the full hold must elapse again after recovery" + mutant `stale-feedback-stop` |
| FM-TIMED-REPLACEMENT-01 | tested | E1+E2 | E1+E2 | test_timed.c "a new command interrupts the old task before dispatch", "replacing the device interrupts the active task", "the old deadline cannot zero the replacement command" + mutants `inherited-device-task`, `replacement-without-interrupt` |
| FM-BRAIN-REPLACEMENT-01 | partial | E1 (host) + E2 (install-failure path) | E1+E2 incl. a first-cycle no-double-integration mutant | `make check-all` (handover mutants): test_handover.c "the new controller's first cycle sends nothing", "the swap itself does not touch the object" + mutant `uninstall-on-failure`; a dedicated no-double-integration mutant is pending |
| FM-BRAIN-INSTALL-FAIL-01 | tested | E1+E2 | E1+E2 | test_handover.c "an invalid install is refused", "the previous controller survived the failed install", "a failed framed install preserves every controller field" + mutant `uninstall-on-failure` |
| FM-BRAIN-EXIT-01 | pending | none | E1+E2 | Planned: kernel context lifecycle (C-01/C-02/C-04) |
| FM-BRAIN-READONLY-01 | pending | none | E1+E2 | Planned: capability layer (C-04) |
| FM-BRAIN-REVOKE-01 | pending | none | E1+E2 | Planned: capability revocation (C-04) |
| FM-BRAIN-CRASH-01 | tested (E1) | E1 (dual-arch QEMU) | E1+E2 | C-02: kernel_verify.c "a user syscall E_NOSYS arrives back as exit status -9", "faulting user context was terminated", "boot context kept running after the user fault"; E2 and mutation script pending |
| FM-IPC-FULL-01 | pending | none | E1+E2 | Planned: endpoint queues and backpressure (IPC stage after C-04) |
| FM-IPC-POINTER-01 | pending | none | E1+E2 | Planned: checked copy-in/out and user-pointer validation; no pointer-taking syscall has landed yet, so this stays unimplemented |
| FM-CONTEXT-RECYCLE-01 | tested (E1) | E1 (dual-arch QEMU) | E1+E2 | `make check`: kernel_verify.c "a reused slot gets a fresh handle", "the old handle a is still dead after reuse", "a dead context cannot be switched to again"; generation-exhaustion retirement path and mutation script pending |
| FM-ADDRESS-SPACE-01 | tested (E1) | E1 (dual-arch QEMU) | E1+E2 | C-02: a private page table per user context (x86_64 four-level copying the kernel map; riscv64 Sv39 root[2]/root[0] split) + "a user page fault kills only that context", "a user write to its own code page is a page fault"; dedicated cross-context peering probes and E2 pending |
| FM-RESOURCE-LEAK-01 | pending | none | E1+E2 | Planned: resource teardown (C-02/C-03) |
| FM-TIME-WRAP-01 | partial | E1+E2 (event-window wrap, task time rollback) | E1+E2 (wait/wake wrap) | Covered: base/verify.c "a window that wraps the clock counter is rejected" + test_timed.c "time rollback leaves the timed state untouched" + mutant `wrapped-deadline`; pending: endpoint-wait and timer-wake wrap paths (C-03) |

ABI layout and pure validation have automated evidence (`make check-abi`: layout probes, 27 structural assertions, three mutants). **This proves layouts and pure functions only**; user-buffer isolation, authority, queueing and register preservation are runtime acceptance belonging to C-01/C-02 and later stages' QEMU evidence, not claimed by this commit.

### 6.2 Ownership: detection / reporting / recovery

"Recovery" names the party that decides the next action; it is not a promise of automatic recovery. Unimplemented layers are marked as planned.

| Test ID | Detected by | Reported by | Recovery owner |
|---|---|---|---|
| FM-DRIVER-REFUSE-01 | Object (device receipt) | `object_device_status()`, monitor `MON_E_DISPATCH` | Brain (reads receipt and decides); preconfigured local policy without a brain |
| FM-DRIVER-TIMEOUT-01 | Planned: request manager | Planned: `TIMEOUT` receipt | Planned: brain or local protection; timeout never implies physical rest |
| FM-DRIVER-LATE-REPLY-01 | Planned: request sequence comparison | Planned: discard counter/event | Planned: request manager ignores the late reply |
| FM-DRIVER-RESTART-01 | Object (device invalidation path) | Failed-sample receipt, `FEEDBACK` event | Brain or local protection; feedback baseline rebuilt by new samples |
| FM-ENCODER-LOSS-01 | Object (failed-sample record) | `object_feedback_fresh()`=false, monitor | Brain stops closed-loop correction; object keeps history, never fabricates zero |
| FM-POSE-INVALID-01 | Object (unit-quaternion check) | Whole sample `FAILED` | Brain or local protection; object keeps the previous measurement |
| FM-FRAME-BROKEN-01 | Object (frame-chain check) | `BLOCKED_FRAME` receipt, monitor `MON_E_RESOLVE` | Execution suppresses old-frame dispatch; brain resumes after reframing |
| FM-FRAME-CYCLE-01 | Object (resolution traversal record) | `OBJECT_RESOLVE_CYCLE`, monitor | Brain fixes the reference configuration; object refuses resolution, pose held |
| FM-COMMAND-WINDOW-01 | Object (issue-time validation) | `MOTION_E_DEADLINE`/window rejection | Brain resubmits inside a window; accepted commands are not rolled back |
| FM-TIMED-ZERO-REFUSED-01 | Object (timed expiry path) | Zero request and its failure recorded separately | Brain or local protection; stop confirmation stays unconfirmed |
| FM-TIMED-FEEDBACK-LOSS-01 | Object (hold-timer interruption) | Confirmation paused, monitor | Object resets the hold; accumulation restarts after recovery |
| FM-TIMED-REPLACEMENT-01 | Object (task binding check) | `OBJECT_TIMED_E_REPLACED`/`E_DEVICE` | Object interrupts the old task; the new command/device binds a new task |
| FM-BRAIN-REPLACEMENT-01 | Control layer (install validation) | Install result and first-cycle behavior | New brain reads state directly; object state untouched |
| FM-BRAIN-INSTALL-FAIL-01 | Control layer (local candidate init) | Install failure return | Control layer keeps the previous controller; object stays controlled |
| FM-BRAIN-EXIT-01 | Planned: context lifecycle | Planned: exit event | Planned: kernel revokes future IPC authority; executor keeps accepted tasks |
| FM-BRAIN-READONLY-01 | Planned: capability layer | Planned: `E_PERMISSION` | Planned: brain requests authority; object side unaffected |
| FM-BRAIN-REVOKE-01 | Planned: capability layer | Planned: `E_PERMISSION` | Planned: grantor re-grants; accepted motion is not rolled back |
| FM-BRAIN-CRASH-01 | Planned: page-fault/trap handling | Planned: controlled-exit event | Planned: kernel tears down that context; other contexts and the executor continue |
| FM-IPC-FULL-01 | Planned: endpoint queue | Planned: `E_AGAIN` | Planned: sender retries or drops; object sequence never advances |
| FM-IPC-POINTER-01 | Planned: copy-in validation | Planned: `E_INVAL` | Planned: caller fixes the buffer; kernel logic does not commit |
| FM-CONTEXT-RECYCLE-01 | Context table (handle-generation lookup) | `kernel_ctx_switch` returns false; `kernel_ctx_alive` returns false | Caller creates a new context; the old handle stays dead |
| FM-ADDRESS-SPACE-01 | Planned: page-fault handling | Planned: contained fault event | Planned: kernel terminates the faulting context; target unchanged |
| FM-RESOURCE-LEAK-01 | Planned: teardown path | Planned: reclamation statistics | Planned: kernel reclaims on the exit path |
| FM-TIME-WRAP-01 | Every layer (overflow checks) | `E_OVERFLOW`/controlled fault | Caller handles the error; wrap is never treated as time regression |

## 7. Real-hardware supplement

Mechanism tests do not prove physical behavior. A real bench must separately cover normal motion, stall, driver refusal, encoder loss, broken frames, hot-plug, timed stop, brain recovery, long runs and stopping latency, with hardware, firmware commit, wiring, parameters and raw logs. Unexecuted bench items remain explicitly unverified.
