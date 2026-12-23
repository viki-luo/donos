# DONos syscall ABI v1 (unreleased revision)

`include/donos/abi_v1.h` is the authoritative layout. v1 has not shipped, so this corrects its draft without incrementing the version. endpoint_* (3/4/5) is implemented (C-04 first version: the endpoint table, generational handles, FIFO, creator-only authority); the full authority system and all other IPC semantics remain unclaimed. No paths or file descriptors are used.

## 1. Entry and registers

| Item | x86_64 | riscv64 |
|---|---|---|
| Instruction / number | int 0x80 / RAX | ecall / a7 |
| Arguments 1–6 | RDI, RSI, RDX, RCX, R8, R9 | a0–a5 |
| Signed i64 result | RAX | a0 |
| Preserved registers | Every GPR except RAX, including RSP | Every GPR except a0, including SP and a7 |
| Return | iretq to RIP after interrupt | sepc += 4 then sret; never repeat ecall |

Argument 4 on x86 is RCX, not syscall's R10. User entry stacks align to 16 bytes; x86 user code disables the red zone, and riscv SP remains 16-byte aligned. Kernel stacks are separate from untrusted user stacks. Floating point and vectors are unsupported initially: user compilation must disable them and violations terminate only that context; implementation must prevent register leakage.

On return the kernel checks CS/SS, user addresses and privilege state, preserves ordinary user flags, and prevents elevation through RFLAGS IOPL/NT or sstatus SPP/SUM. Never copy untrusted privilege bits blindly. Exceptions and argument rejection must preserve the specified registers. Verified under the QEMU self-test: after a syscall round trip the user RFLAGS carry zero IOPL/NT/VM residue, and a U-mode read of sstatus is an illegal instruction that terminates the context (no SPP/SUM leak); a CPL3 popfq setting IOPL is silently masked by QEMU rather than raising #GP - that path moves to the real-hardware checklist.

## 2. Calls

Unused argument registers must be zero. Success is nonnegative and errors negative.

sys_yield (6) semantics: the call saves the complete user machine state and hands control immediately back to the boot context (the executor); the context survives and is re-scheduled by the rotation, resuming at the trap-return point with return value 0. This is a real cooperative yield, not a placeholder return.

| Number | Name | Arguments | Success |
|---:|---|---|---|
| 1 | sys_motion_apply | input_ptr, input_size | 0 |
| 2 | sys_object_read | wire, output_ptr, output_size | 0 |
| 3 | sys_endpoint_create | capacity, flags | endpoint (1..INT64_MAX) |
| 4 | sys_endpoint_send | endpoint, input_ptr, input_size | 0 |
| 5 | sys_endpoint_wait | endpoint, output_ptr, output_size, timeout_ns | 0 |
| 6 | sys_yield | none | 0 |
| 7 | sys_exit | status | never returns |
| 8 | sys_time_read | none | kernel monotonic ns (<=INT64_MAX) |

`sys_time_read` uses the architecture-backed kernel monotonic clock, separate from the object execution clock: x86_64 currently derives it from the 100 Hz PIT tick, while riscv64 uses the time CSR. `object_now_ns()` remains the object-period/feedback timeline and must not be used as the syscall timeout or kernel scheduler clock.

endpoint_* (C-04 first version): a 4-slot endpoint table, generational handles (never reused), a per-endpoint FIFO (capacity 1..16; a full queue returns E_AGAIN without overwrite). input_ptr/output_ptr are 144-byte message buffers in the user stack page; the kernel validates them through the user-page alias (VA range check plus pool address translation and **8-byte alignment** — an unaligned pointer is refused with E_INVAL). On successful enqueue the kernel backfills the message's source=sender and the per-endpoint increasing sequence (starting at 1). First-version authority: only the creator may read and write. wait with `timeout_ns=0` is a single poll and returns E_AGAIN when empty; with `timeout_ns>0` the user context enters a WAITING park and the scheduler resumes it on message arrival or deadline with 0/E_TIMEOUT. A stale-generation handle (retired slot or generation mismatch) returns **E_DEAD**; a malformed handle returns E_INVAL; a refused send (full queue / permission / validation) never clears the caller's input buffer.

Capacity is 1..16, create flags=0. Unknown calls return E_NOSYS. time_read returns E_OVERFLOW above the signed result range, never negative time. Endpoint encoding/allocation must stay <=INT64_MAX; zero is invalid, exhausted generations retire. Object wires retain full u64 identity and differ from endpoint handles.

## 3. Layouts

Only 64-bit little-endian targets, fixed-width integers and natural 8-byte structure alignment are supported. No native pointers, long, bool or compiler enums cross the boundary. Sizes match exactly, including inputs and outputs; shorter and larger structures are refused. Every header is `u32 abi_version=1, u32 size_bytes`.

### Motion donos_motion_v1: 96 bytes

| Offset | Type | Field |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=96 |
| 8,16 | u64,u64 | wire, frame (0 world) |
| 24,32 | u64,u64 | issued_at_ns, duration_ns (acceptance window) |
| 40,44 | u32,u32 | dof (1..6), reserved0=0 |
| 48 | i64[6] | motion_q (first three m/s, last three rad/s, Q32.32) |

Unused axes are zero. Future/empty-window events return E_INVAL; endpoint addition overflow E_OVERFLOW; beyond the inclusive window E_DEADLINE. All i64 patterns are structurally legal; device limits and checked conversions may still refuse them. The ABI never clamps. Window expiry does not revoke accepted motion.

### Object snapshot donos_object_v1: 136 bytes

| Offset | Type | Field |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=136 |
| 8 | i64[3] | position_q (metres) |
| 32 | i64[4] | orientation_q (unit w,x,y,z quaternion; zero means undeclared) |
| 64,88 | i64[3],i64[3] | linear_q, angular_q |
| 112,120 | u64,u64 | sample_success_at_ns, observed_at_ns |
| 128,132 | u32,u32 | sample_status, flags |

Sample status: 0 UNTRIED, 1 OK, 2 FAILED, 3 NO_CALLBACK. Flags: bit0 SAMPLE_VALID, bit1 DEVICE_ATTACHED, others zero. **There is no FEEDBACK_FRESH bit.** Objects report facts; brains choose policy: current device attached, a successful sample exists, latest attempt OK, observed>=success, and age within the brain's threshold. SAMPLE_VALID alone does not mean fresh. With no successful sample success=0 and valid=0; time zero alone never determines validity.

### IPC donos_message_v1: 144 bytes

| Offset | Type | Field |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=144 |
| 8,16,24,32 | u64 each | sequence, source, destination, issued_at_ns |
| 40,44 | u32,u32 | kind, flags=0 |
| 48 | u64[12] | payload (96 bytes) |

Kind 0 is opaque, 1 motion; others refused. Send input source/sequence must be zero and destination equals the endpoint argument. Successful enqueue assigns trusted sender identity and per-queue sequence in the kernel; sequence starts at 1, exhaustion refuses without advancing. Opaque data fills 96 bytes; motion encodes a 96-byte motion structure whose receiver separately validates layout and acceptance window. Decode using memcpy into a distinct structure, not an incompatible pointer cast.

IPC success means enqueued, not object acceptance. sys_motion_apply is the sole direct user motion entry. Generic IPC never automatically bypasses authority to call base_apply; the receiving service needs its own authorization. IPC and object command sequences are separate. Payload integers have no kernel-pointer semantics and must never be dereferenced as kernel addresses.

## 4. Authority and lifecycle

Implementation is deferred. Identity comes from the current kernel context, never user claims. Capabilities are looked up by current context plus the full generation-bearing wire: APPLY for motion target, READ for non-world frame, READ for object_read. Endpoints use separate SEND/RECEIVE/OWN permissions: creator receives OWN/RECEIVE, the trusted root bootstrap grants SEND. The eight-call surface does not yet expose user delegation; ATTACH/DELEGATE are reserved for later interfaces.

Insufficient authority is E_PERMISSION; dead generations E_NO_WIRE/E_DEAD. Revocation and exit block future operations without rolling back accepted motion. Device replacement inherits no feedback validity, task or stop confirmation. Bootstrap grants, revocation and fault recovery need separate runtime tests; layout gates cannot prove them.

## 5. Buffers, commit semantics and waits

User buffers align to 8 bytes and have exact lengths. Check pointer+length overflow, canonical user range and required page permissions. Fully copy input before validation/commit; no direct dereference. A failing copyout may already have partially written user memory: return E_INVAL and require the caller to discard the entire output. Kernel logical updates do not commit; receive copy failure preserves the queued message until a complete copy succeeds. Single-core code must prevent mapping changes during the copy; future concurrency requires pinning or equivalent protection.

Timeouts are finite relative durations; zero polls, no infinite sentinel. Checked u64 now+timeout returns E_OVERFLOW on overflow and never wraps. Check order: endpoint/authority/buffer validity, queued message, expiry. A queued message therefore wins at an equal timestamp. Empty poll returns E_AGAIN; nonzero elapsed wait E_TIMEOUT. Full send returns E_AGAIN without overwriting or allocating sequence. Overflow of the underlying monotonic clock is a controlled platform fault, not a new epoch.

## 6. Errors and evidence

E_INVAL=-1, E_NO_WIRE=-2, E_NO_FRAME=-3, E_PERMISSION=-4, E_AGAIN=-5, E_TIMEOUT=-6, E_OVERFLOW=-7, E_DEAD=-8, E_NOSYS=-9, E_LIMIT=-10, E_DEADLINE=-11; see the public macros. Internal motion_status_t needs explicit mapping, not a cast. Errors never imply rest or zero feedback.

`make check-abi` compiles dual-architecture layout/endian/width probes, runs host pure-structure and payload-roundtrip tests, and rejects width/payload/reserved-field mutants. It does not test user addresses, authority, queues, saved registers or privilege isolation; those remain pending runtime acceptance items in the fault matrix.

