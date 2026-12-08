# DONos syscall ABI v1

This document freezes the first user-mode ABI. It is a contract for subsequent implementation, **not a claim that these syscalls are already implemented**. It uses no file descriptors, paths or `ioctl`.

## 1. Calling convention

| Item | x86_64 | riscv64 |
|---|---|---|
| Instruction | `int 0x80` | `ecall` |
| Syscall number | `RAX` | `a7` |
| Arguments 1–6 | `RDI, RSI, RDX, RCX, R8, R9` | `a0–a5` |
| Return value | `RAX`, signed 64-bit | `a0`, signed 64-bit |
| Return address | `iretq` to user RIP | `sret` to `sepc` |

Arguments are 64-bit unsigned bit patterns. The return value is nonnegative on success or a negative error. The kernel must preserve every register declared nonvolatile by the ABI and must never treat user register contents as a kernel pointer.

`int 0x80` was chosen for x86_64 because the existing IDT/iretq path can be reused. Argument 4 is `RCX`, not the `R10` used by the `syscall` instruction. Changing the entry mechanism requires an ABI version bump; register meanings must not change silently.

## 2. Common rules

- Every structure starts with `u32 abi_version` and `u32 size_bytes`; v1 uses `abi_version=1`.
- Sizes are bytes, reserved fields must be zero, and nonzero reserved fields return `DONOS_E_INVAL`.
- Every input/output pointer is a user virtual address. The kernel validates user range, length, alignment and accessibility before copying; it never dereferences user pointers directly.
- Output structures are committed only when the whole operation succeeds; failure cannot leave a partial update.
- Events and messages contain no kernel pointers. Handles, contexts, endpoints and address spaces carry generations and dead handles never revive.
- `sys_time_read` returns monotonic nanoseconds. If the signed 64-bit range is exceeded it returns `DONOS_E_OVERFLOW` rather than wrapping to a negative time.
- Future events are refused. `duration_ns=0`, a wrapping endpoint or an expired window is an error. Window expiry does not revoke accepted motion.
- Exiting a context revokes future command authority, not motion an object already accepted.

## 3. Numbers and arguments

| Name | Number | Arguments | Success result |
|---|---:|---|---|
| `sys_motion_apply` | 1 | `event_user_ptr` | 0 |
| `sys_object_read` | 2 | `wire, output_user_ptr` | 0 |
| `sys_endpoint_create` | 3 | `queue_capacity, flags` | endpoint handle |
| `sys_endpoint_send` | 4 | `endpoint, message_user_ptr, message_size` | 0 |
| `sys_endpoint_wait` | 5 | `endpoint, message_user_ptr, timeout_ns` | 0 |
| `sys_yield` | 6 | none | 0 |
| `sys_exit` | 7 | `status` | no return |
| `sys_time_read` | 8 | none | current nanoseconds |

Unknown syscall numbers return `DONOS_E_NOSYS`.

Endpoint capacity is 1–64 and `flags` must be zero. `sys_endpoint_wait` waits only when the queue is empty and the timeout has not elapsed. `timeout_ns=0` polls once and returns `DONOS_E_AGAIN`; a dead endpoint returns `DONOS_E_DEAD`; expiry returns `DONOS_E_TIMEOUT`.

A full queue returns `DONOS_E_AGAIN` to `sys_endpoint_send`; old messages are never overwritten and object command sequence is not advanced. A failed send cannot simultaneously be reported as object acceptance.

## 4. Motion event v1 (96 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 96` |
| 8 | `u64` | `wire` |
| 16 | `u64` | `frame`; zero is the world frame |
| 24 | `u64` | `issued_at_ns` |
| 32 | `u64` | `duration_ns`, acceptance window |
| 40 | `u32` | `dof`, 1–6 |
| 44 | `u32` | `reserved0 = 0` |
| 48 | `i64[6]` | `motion_q`, Q32.32 |

`motion_q[0..2]` is linear velocity in m/s and `motion_q[3..5]` is angular velocity in rad/s. Entries beyond `dof` must be zero. A nonzero `frame` must be a live wire for which the caller has appropriate authority.

## 5. Object-read result v1 (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 128` |
| 8 | `i64[3]` | `position_q`, metres |
| 32 | `i64[4]` | `orientation_q`, unit quaternion `{w,x,y,z}`; all zero means undeclared |
| 64 | `i64[3]` | `linear_q`, m/s |
| 88 | `i64[3]` | `angular_q`, rad/s |
| 112 | `u64` | `sample_success_at_ns` |
| 120 | `u32` | `sample_status` |
| 124 | `u32` | `flags` |

`sample_status`: `0=UNTRIED`, `1=OK`, `2=FAILED`, `3=NO_CALLBACK`.

`flags`: `bit0=SAMPLE_VALID`, `bit1=FEEDBACK_FRESH`, `bit2=DEVICE_ATTACHED`; all other bits must be zero. Historical values and `SAMPLE_VALID` do not imply current freshness. Freshness depends on the latest success, latest attempt result and the caller-selected maximum age.

## 6. IPC message v1 (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 128` |
| 8 | `u64` | `sequence` |
| 16 | `u64` | `source` |
| 24 | `u64` | `destination` |
| 32 | `u64` | `issued_at_ns` |
| 40 | `u32` | `kind`, must be zero in v1 |
| 44 | `u32` | `flags = 0` |
| 48 | `u64[10]` | `payload` |

The sending endpoint assigns `sequence`; the receiver cannot forge an accepted sequence. The kernel fills `source` and never trusts the user-provided value. `payload` is opaque and uses the motion-event v1 layout for motion; it cannot carry a kernel address.

## 7. Error codes

| Name | Value | Meaning |
|---|---:|---|
| `DONOS_E_INVAL` | −1 | invalid structure, version, argument or pointer |
| `DONOS_E_NO_WIRE` | −2 | missing wire or generation mismatch |
| `DONOS_E_NO_FRAME` | −3 | missing or unusable reference frame |
| `DONOS_E_PERMISSION` | −4 | insufficient or revoked authority |
| `DONOS_E_AGAIN` | −5 | full/empty queue; nonblocking operation cannot complete |
| `DONOS_E_TIMEOUT` | −6 | wait or driver reply timed out |
| `DONOS_E_OVERFLOW` | −7 | time, sequence or numeric overflow |
| `DONOS_E_DEAD` | −8 | endpoint, execution context or device exited |
| `DONOS_E_NOSYS` | −9 | unknown syscall |
| `DONOS_E_LIMIT` | −10 | declared capability or capacity exceeded |
| `DONOS_E_DEADLINE` | −11 | command passed its acceptance window |

Internal `motion_status_t` may map to these values, but the ABI does not freeze every internal error code. No error may be translated into “stopped” or “zero feedback”.

## 8. Compatibility checks

Tests must cover wrong versions, wrong sizes, nonzero reserved fields, invalid dof, out-of-range pointers, dead handles, revoked capabilities, unknown calls, queue backpressure and time wrap. Both architectures must return the same semantics even though their entry registers differ.
