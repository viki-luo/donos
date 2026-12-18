# External brain serial protocol (R3/R4)

[中文](brain-link.md)

## 1. Boundary

The brain is an independent host program outside QEMU. DONos owns accepted tasks in the execution layer. A disconnected link only means no new bytes arrive; an accepted task continues autonomously. Communication never blocks the executor.

The task engine and the link are **product mechanisms**: they are built into the `SELFTEST=0` release firmware and run in its main loop (`make check-brainlink-release` runs this file's whole acceptance against the release images). Current scope: one kernel-owned demo axis and one active task. Capability selection, multiple axes and endpoint IPC belong to later C-04/IPC work.

### Transports (QEMU and the real UART)

The acceptance driver has two transports with identical protocol assertions:

- QEMU (default): spawns QEMU and drives it over a TCP serial backend;
- `--serial-port COM5` (or `/dev/ttyUSB0`, with `--baud 115200`): talks to DONos on the bench over the physical UART — scenarios B-02 and beyond in the bench plan (hardware-bench.md) use this path.

**Real-UART path status (stated honestly)**: the code is implemented and the QEMU path regression is green; the physical-serial timing, reset and reconnect flows are **unverified** — today's `wait_live` depends on the boot banner `--- live:`, so a board that is already running needs a reset first (or a reset/reconnect flow added to the tool).

Host time is only used for the script's own waits and timeouts; it never participates in any kernel-side deadline.

**Status of the host-side cancel check (stated honestly)**: three attempts to verify CANCEL deterministically on the host side failed CI three times with three signatures; the root cause is that under icount the guest outruns the host by enough that the two-frame sequence has no reliable window - the phase was withdrawn per the recorded discipline, and the deterministic cancel coverage stays in the kernel selftest (kernel_verify.c). If a hardware route restarts, physical serial has different time constants and this can be re-evaluated.

## 2. Frames

All integer fields are little-endian. Requests and receipts share this layout:

| Field | Size |
|---|---:|
| `ver=1` | 1 byte |
| `type` | 1 byte |
| `seq` | 1 byte |
| `payload_len` | 1 byte |
| `payload` | 0..32 bytes |
| `checksum` | 2 bytes |

The checksum is the low 16 bits of the byte-wise sum over header and payload. Only a complete, checksum-valid frame may change task state. If a partial frame is idle for more than 100 ms, it is refused with `BL_REJ_RX_TIMEOUT` and the receive state machine resets without touching an accepted task; a later valid frame resynchronises the link.

### Requests

- `type=0x01 BL_REQ_TASK`: a 32-byte payload containing `request_id:u32`, `target:i64`, `tolerance:i64`, `rate:i64`, `period_ns:u32`, in that order. Position and rate use Q32.32.
- `type=0x02 BL_REQ_QUERY`: empty payload.
- `type=0x03 BL_REQ_CANCEL`: empty payload. Cancels the current active task (issues a stop request, sets `cancelled`); idempotent — an ACCEPT is returned even with no active task.

### Busy and replacement semantics

A task **holds the axis** from acceptance until its stop is confirmed: completion (done), or cancel/fault with the stop confirmed. While the axis is held, a task request carrying a **new** `request_id` is refused (`BL_REJ_BUSY`) and the holding task stays intact; replacement requires CANCEL **and the stop confirmation** (device mode: the driver accepted the zero command and the encoder sampled zero speed). Accepting a new task before rest is proven means re-energising an axis whose rest is unproven.

A retry of the same `request_id` is always ACKed (deduplication takes precedence over the busy check) and never restarts the task. `request_id` uniqueness is the brain's per-session duty; after a DONos restart `last_request` resets to zero and no task survives the reboot (a reconnect is a new session). A permanently unconfirmed stop — for example with the device offline — keeps holding the axis until reboot; that is the honest safety posture.

### Receipts

Receipt frames are encoded on the serial line as hexadecimal rows (two hex characters per byte plus a newline).

- `0x81 ACCEPT`: `request_id:u32`. A duplicate request is acknowledged but never restarts the task.
- `0x82 REJECT`: `request_id:u32`, `len_seen:u8`, `reason:u8`.
- `0x83 STATUS`: a 16-byte payload containing `request_id:u32`, `done:u8`, `command_zero:u8`, `stop_requested:u8`, `stop_confirmed:u8`, `fault:u8`, `target_reached:u8`, `stop_unconfirmed:u8`, `cancelled:u8`, `position_m:i32`, in that order.

`done` means "target held and stop confirmed": in device mode this requires a fresh post-request zero-speed sample; the no-device model confirms when the zero command is accepted. `target_reached` only says the position error entered the tolerance band, independently of stop confirmation. `fault` carries the task fault enum (0 = none). `position_m` is the whole-metres part of position; the object state interface remains the source of exact position.

Replacement semantics: a new `request_id` replaces the current task (cancel-and-replace); a refused request (over-limit, invalid parameters) leaves the active task untouched — its target, state and commands stay as they were.

## 3. Safety and stopping

A task may configure an overall timeout, a stall timeout and a maximum feedback age. A latched fault requests zero speed. Stop requested, zero accepted by the driver and stop confirmed by feedback are distinct facts. Only fresh zero-speed feedback sampled after the stop request can confirm rest; stale or failed feedback remains unconfirmed.

## 4. Host acceptance

Build the self-test images, then run:

```sh
python3 tools/brain_link.py --arch x86_64
python3 tools/brain_link.py --arch riscv64
```

The script starts QEMU, waits for the live loop, submits a task and disconnects. It then reconnects to query completion and verifies that a duplicate request does not restart motion and a partial frame followed by disconnect is not accepted. Raw serial output is saved as `build/brainlink-<arch>-serial.log`.

## 5. Evidence boundary

The kernel self-test injects bytes directly; the host tool uses the real TCP serial backend. Together they cover protocol parsing, autonomous completion after disconnect, duplicate suppression and partial-frame disconnect. No electrical unplug is injected, and no claim is made about physical stopping distance, bus timing or a hardware safety rating.
