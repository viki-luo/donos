# Nerve-independent execution: lifecycle contract

This document freezes the Group B contract: **a brain may leave, and the object still completes the work it already accepted.** It is implementation input for Group C (execution contexts, preemption, authority, driver isolation), **not a claim that an executor, preemption or user mode already exists.** Today `object_run()` is still advanced by the `kmain.c` main loop, with brains running cooperatively in the same kernel mode.

## 1. Why this contract exists

The current design already guarantees self-sustaining accepted commands, stateless brain hot-swap and unchanged commands after brain uninstall. But all of that rests on one implicit premise: **the main loop keeps running.** Once a brain becomes an exitable execution context, three previously hidden questions must be answered:

1. After a brain busy-waits or crashes, **who keeps calling `object_run()`**?
2. When a brain exits, **who owns the task it issued**?
3. When a driver hangs, **how does the executor avoid being dragged down**?

Without answers, "the nerve is independent of the brain" is a slogan.

## 2. B-01: Executor ownership

### 2.1 What the executor is

The executor is the **only kernel entity entitled to advance `object_run()`.** It:

- Advances execution, sampling and timed tasks for every object on a fixed period.
- Maintains the execution clock and step counters.
- On timed-task expiry, requests zero velocity per the task's rule and records receipts.
- Does not choose targets, plan paths or run control laws — those belong to brains.

### 2.2 What the executor is not

- **Not a brain**: it produces no new motion intent; it executes accepted intent.
- **Not the base**: `base/` keeps validating wires and forwarding primitives only. The executor lives in `kernel/` and advances through the existing `object_run()`; the base never learns about processes.
- **Not the scheduler**: the executor is one of the scheduled entities; scheduling policy belongs to C-03.

### 2.3 Lifecycle

| Event | Executor | Object task state | Object memory |
|---|---|---|---|
| Brain exits normally | **keeps running** | retained | retained |
| Brain crashes | **keeps running** | retained | retained |
| Brain authority revoked | **keeps running** | retained; new commands refused | retained |
| New brain takes over | **keeps running** | retained; new brain reads state only | retained |
| Driver hangs | **keeps advancing other objects** | that device marked `TIMEOUT`, stop unconfirmed | retained |
| Frame chain broken | **keeps sampling** | old-frame dispatch suppressed | retained |
| Device replaced | **keeps running** | old task interrupted; new device binds a new task | retained |
| Timed task expires | **applies the task's expiry rule** | zero request, receipt and confirmation recorded separately | retained |

**The executor's lifecycle is bound to the system, never to a brain.** Reclaiming a brain's resources must not free object tasks, measured state or timed tasks.

### 2.4 Ownership boundary

```text
brain ──(submit inside window)──▶ object.command ──(executor reads each period)──▶ device
                                        │
                                        └── measurement/receipt/task ◀── executor maintains
```

- Once accepted, a command belongs to the **object**, not to the brain that submitted it.
- Brain exit revokes only **future** submission authority (IPC capabilities); it never touches accepted commands.
- The executor reads object commands and advances them; it owns nothing and modifies no command.
- Brain reads are read-only snapshots; the read path never writes.

## 3. B-02: Accepted-task survival rules

### 3.1 Terms

- **Accepted task**: a motion command the object has accepted, plus any timed task bound to it.
- **Continued execution**: the executor keeps advancing that command's integration, dispatch and sampling.
- **Physical motion**: what the device actually does, proven by independent feedback, never inferred from "continued execution".

**Continued execution ≠ physical motion.** Advancing a command only keeps dispatch and sampling alive; whether the device really moves is still the feedback's word.

### 3.2 Event matrix

| Lifecycle event | Accepted task | New commands | Timed task | Must record | Forbidden inference |
|---|---|---|---|---|---|
| Brain exits normally | continues | that brain's later submits return `E_DEAD` | continues | exit event; task unchanged | task was cleared |
| Brain crashes | continues | same | continues | exit reason; task unchanged | task cleared; object stopped |
| Authority revoked | continues | `E_PERMISSION` | continues | revocation event | accepted command rolled back |
| New brain takes over (authorized) | continues until a new command is accepted | allowed | continues until replaced | takeover event; first cycle schedules only | state migrated from old brain |
| New command accepted | old command **replaced** (not merged) | becomes the new accepted task | old task interrupted `E_REPLACED`; new task binds the new sequence | replacement event | old deadline governs the new command |
| Timed expiry | zero requested | — | `EXPIRED → ZERO_REQUESTED → ZERO_ACCEPTED/REFUSED` | each step receipted separately | expiry means stopped |
| Driver refuses zero | stop stays unconfirmed | — | `ZERO_REFUSED` | refusal receipt | stopped |
| Feedback lost | confirmation paused | — | hold timer reset | feedback-loss event | historical zero confirms rest |
| Feedback recovered | hold restarts accumulating | — | accumulation resumes | recovery event | immediate confirmation |
| Device replaced | old task interrupted | — | `E_DEVICE`; new device has no task | interruption event | new device inherits confirmation |
| Frame chain broken | old-frame dispatch suppressed; sampling continues | new commands need a valid frame | task retained (if the frame recovers) | `BLOCKED_FRAME` | world coordinates still correct |
| Driver timeout | that device marked `TIMEOUT` | — | never enters confirmed stop | timeout event | zero accepted; stopped |

### 3.3 Replacement rule

When a new command is accepted:

1. The old command is replaced wholesale — **never merged or stacked**.
2. The old timed task is interrupted with `OBJECT_TIMED_E_REPLACED`.
3. A new timed task (if any) binds the **new** command sequence.
4. The old deadline cannot act on the new command (already verified by the `replacement-without-interrupt` mutant in `falsify-timed-motion.sh`).
5. Measured object state (position, orientation, velocity) is not reset by replacement.

### 3.4 Expiry while the brain is offline

When a timed task expires and its submitting brain is gone:

- The executor **still requests zero velocity** per the task's own rule.
- The expiry action is defined by the task, not by the brain; no brain needs to be online.
- Stop confirmation still depends on independent feedback; it is not relaxed because the brain left.
- Local protection (e.g. overspeed monitoring) keeps running in the executor/monitor.

**The expiry action belongs to the task, not to the brain.** This is "the nerve still completes the scheduled work" made literal.

## 4. B-03: Longitudinal acceptance log

### 4.1 Purpose

From the log alone one must be able to tell: was the task wrongly deleted after brain exit? did execution stall? was command acceptance misreported as physical success?

### 4.2 Fields

Every record carries:

| Field | Meaning |
|---|---|
| `t_ns` | monotonic nanoseconds (executor clock) |
| `seq` | log sequence, strictly increasing |
| `kind` | record type (see 4.3) |
| `ctx` / `ctx_gen` | execution-context id and generation; 0 for kernel events |
| `wire` / `wire_gen` | object handle and generation; 0 for non-object events |
| `dev_gen` | device generation; 0 when no device |
| `cmd_seq` | object command sequence |
| `task_id` | timed-task id; 0 when none |
| `detail` | type-specific signed 64-bit value |

No kernel pointers; all integers are fixed-width.

### 4.3 Record kinds (v1)

| `kind` | Name | `detail` | Emitted by |
|---:|---|---|---|
| 1 | `CTX_CREATE` | 0 | kernel |
| 2 | `CTX_EXIT` | exit status (negative = abnormal) | kernel |
| 3 | `CAP_GRANT` | permission bits | kernel |
| 4 | `CAP_REVOKE` | permission bits | kernel |
| 5 | `CMD_SUBMITTED` | ABI return code | syscall layer |
| 6 | `CMD_ACCEPTED` | 0 | object (via executor) |
| 7 | `CMD_REPLACED` | previous `cmd_seq` | object |
| 8 | `DISPATCH_RESULT` | `ACCEPTED/FAILED/BLOCKED_FRAME/NO_CALLBACK/TIMEOUT` | object |
| 9 | `SAMPLE_RESULT` | `OK/FAILED/NO_CALLBACK` | object |
| 10 | `TASK_ARMED` | expiry time (low 64 bits) | object |
| 11 | `TASK_EXPIRED` | 0 | object |
| 12 | `ZERO_REQUESTED` | 0 | object |
| 13 | `ZERO_RESULT` | driver return code | object |
| 14 | `STOP_CONFIRMED` | hold duration ns | object |
| 15 | `TASK_INTERRUPTED` | `OBJECT_TIMED_E_*` | object |
| 16 | `BRAIN_TAKEOVER` | new `ctx` | kernel |
| 17 | `EXEC_TICK` | objects advanced this period | executor |
| 18 | `EXEC_OVERDUE` | overdue ns | executor |
| 19 | `DRIVER_TIMEOUT` | request sequence | request manager (pending) |

### 4.4 Properties the log must prove

| Property | How to decide |
|---|---|
| Task survives brain exit | after `CTX_EXIT`, `EXEC_TICK`/`SAMPLE_RESULT` for the same `wire` keep appearing; `CMD_ACCEPTED` never cleared |
| Brain exit is not stop | after `CTX_EXIT`, **no** fabricated `STOP_CONFIRMED` |
| Revocation blocks new commands | after `CAP_REVOKE`, `CMD_SUBMITTED` for the same `ctx` returns `E_PERMISSION` |
| Expiry does not need the brain | after `CTX_EXIT`, `TASK_EXPIRED → ZERO_REQUESTED → ZERO_RESULT` still appears |
| Stop confirmation needs feedback | `STOP_CONFIRMED` is preceded by sufficient `SAMPLE_RESULT=OK` |
| Executor is not starved | consecutive `EXEC_TICK` gaps stay within the C-03 threshold |
| Replacement does not reset state | positions in `SAMPLE_RESULT` are continuous across `CMD_REPLACED` |

### 4.5 Relationship to existing mechanisms

`object_device_status()`, `object_timed_status()` and `object_step_count()` already expose receipts, timed state and step counts. The log layer serializes these facts in time order and **adds no new state semantics**. The structural-validation approach of `tools/bench_log.py` can be reused for the log gate.

## 5. Constraints on Group C

| Stage | Must honor |
|---|---|
| C-01 execution contexts | the context exit path never touches the object table; `ctx_gen` is monotonic and never reused |
| C-02 user-mode isolation | a page fault terminates that context; the executor and other contexts continue |
| C-03 preemption | the executor has a defined period and max-gap threshold; overruns log `EXEC_OVERDUE`, no stale-step catch-up |
| C-04 authority and takeover | `CAP_REVOKE` affects future submits only; after `BRAIN_TAKEOVER` the first cycle only schedules |
| C-05 driver isolation | `DRIVER_TIMEOUT` never leads to `STOP_CONFIRMED` |

## 6. Explicitly out of scope

- Scheduling policy and priority numbers (C-03).
- Capability table storage and lookup (C-04).
- Log persistence and transport (later).
- Executor replication under SMP (not in the first version).
- Real-hardware stopping latency (bench acceptance).

## 7. How this is accepted

This is a design document; its executable acceptance lands in Group C as QEMU tests per stage. Group B's own gate is: **documents exist in pairs, do not conflict with existing design decisions (§9 concurrency model, decisions 16/22/28/38), and use terms consistent with the ABI document.**
