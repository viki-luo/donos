# DONos microkernel architecture and boundaries

## 1. Goal

DONos aims to be a microkernel OS whose control plane is motion, not a rename of Linux/Windows file APIs and not an attempt to call processes, memory or permissions “motion”. Motion is the control semantic; isolation, execution and resource ownership are provided by separate microkernel mechanisms.

The repository already contains the motion base, an object-side reference implementation and host/QEMU evidence. This document freezes the boundaries for subsequent work; **it does not claim that user mode, independent address spaces, scheduling or controlled IPC already exist.**

## 2. Layers

```text
arch/       boot, traps, page tables, clocks, user/kernel entries
kernel/     execution contexts, address spaces, IPC, capabilities, lifecycle
base/       motion base: wire validity and motion-primitive forwarding
object/     the object-side reference implementation currently in base/object.c
drivers/    device adaptation, unit conversion and hardware access
brain/      replaceable control policies
user/       user-mode brains, drivers and system services
```

The call path is:

```text
user brain → microkernel syscall → capability check → base_apply → object
```

`kernel/` may hold execution contexts, address spaces, endpoints, capabilities and resource lifecycle, but not the object's world-motion model. `base/` knows no processes, and no process may bypass the authority layer to call an object directly.

## 3. Base boundary

- The base tracks wire identity, generations and motion-primitive forwarding only.
- It does not manage processes, address spaces, files, scheduling, device types, object poses or control policies.
- It provides no generic `stop()`; stopping is zero velocity plus independent feedback, not deletion of motion state.
- `duration_ns` is the command acceptance window, not run time or an automatic stop deadline.
- Wire generations prevent stale-handle misuse; they are not world state.
- Objects retain measurements, sample times and timed tasks; a brain does not own object state.

## 4. Brain/object relationship

- A brain produces intent; an object executes accepted intent.
- With no new instruction, an object continues the established command and does not invent a new one.
- Brain departure revokes future IPC authority, not motion the object already accepted.
- A replacement brain is re-authorized and reads object state directly; no history is migrated from the old brain.
- Brain replacement must not integrate twice or alter measured state; its first control cycle only establishes a time baseline.
- A brain crash must not corrupt the kernel or other address spaces, but it also does not prove that the object has stopped.

## 5. Driver and fault boundaries

- Driver acceptance is not physical motion, and accepted zero is not physical rest.
- A failed encoder preserves historical values but marks feedback invalid; it never fabricates zero speed.
- A broken frame suppresses old-frame dispatch while independent sampling continues.
- Driver exit or timeout invalidates relevant feedback and timed tasks and must not block the main motion loop forever.
- Timeout means no valid reply, not driver refusal, disconnection or physical rest.
- Device replacement inherits no old feedback validity, timed task or stop confirmation.

Current synchronous driver callbacks cannot provide timeout isolation. A preemptible request/reply model is required; a timeout counter alone is not sufficient.

## 6. Authority

A capability binds its owner, object wire generation and permission bits. Minimum permissions are `READ / APPLY / ATTACH / DELEGATE`.

- `READ`: read object state and receipts.
- `APPLY`: submit motion primitives.
- `ATTACH`: attach, replace or detach a device.
- `DELEGATE`: delegate the capability to another execution context.

Delegation is revocable, and capabilities cannot be used after their owner exits. Authority checks belong to the microkernel, not the motion base. The root service performs initial delegation; a valid wire does not imply universal access.

## 7. Non-goals and order

The first version does not target POSIX, a full filesystem, a generic device framework or SMP. Syscalls, user-mode isolation, execution lifecycle, controlled IPC and driver recovery come first; multicore is optional later.

Every stage retains the existing purity, boundary, dual-architecture, host-test, mutation and release-image gates. Host or QEMU results are never presented as real-hardware acceptance.
