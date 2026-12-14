# External brain serial protocol (R3/R4)

[中文](brain-link.md)

## 1. Boundary

The brain is an independent host program outside QEMU. DONos owns accepted tasks in the execution layer. A disconnected link only means no new bytes arrive; an accepted task continues autonomously. Communication never blocks the executor.

Current scope: one kernel-owned demo axis and one active task. Capability selection, multiple axes and endpoint IPC belong to later C-04/IPC work.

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

### Receipts

Receipt frames are encoded on the serial line as hexadecimal rows (two hex characters per byte plus a newline).

- `0x81 ACCEPT`: `request_id:u32`. A duplicate request is acknowledged but never restarts the task.
- `0x82 REJECT`: `request_id:u32`, `len_seen:u8`, `reason:u8`.
- `0x83 STATUS`: `request_id:u32`, `done:u8`, `command_zero:u8`, `reserved:u16`, `position_m:i32`.

`position_m` is the whole-metres part of position; the object state interface remains the source of exact position.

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
