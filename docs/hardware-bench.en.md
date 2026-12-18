# Real single-axis bench acceptance plan (P3)

[中文](hardware-bench.md)

## 1. Goal and boundary

On a real controller board + motor + driver + encoder, validate the core promises already proven under QEMU on the software side:

- after the brain (an external host program) disconnects, DONos autonomously completes an accepted "reach target position and stop" task;
- stall, feedback loss and travel-limit hits trigger local protection that aborts first;
- stop request and stop confirmation stay separate; "stopped" is never faked.

Boundary: this plan excludes electrical safety certification, certified e-stop hardware design, and power-loss holding (brake) selection; those are follow-on designs that need the bench data as input.

## 2. Architecture constraints (they decide the board)

Hard dependencies of the current DONos riscv64 port:

| Dependency | Where | Note |
|---|---|---|
| RV64IMA(C) ISA | port target `rv64imac` | RV32 is unusable (trap frame and pointers are 64-bit) |
| Sv39 paging | C-02 user isolation (page-table construction) | user-mode isolation is built entirely on paging; an MMU-less chip cannot run the existing isolation model |
| SBI boot convention | `boot.S` + OpenSBI (QEMU `-bios default`) | on real silicon, the T-Head OpenSBI D1 branch substitutes |
| 16550-compatible UART | `console.c` | QEMU virt at 0x10000000; Allwinner D1s at 0x02500000, also 16550-compatible |
| CLINT/SBI timer | `trap.c` (SBI TIME extension) | D1s also goes through SBI TIME |

**Conclusion: the board must be an RV64 chip with an MMU (Sv39).** K210 (RV64IMAC, no MMU) is cheap and matches the ISA, but cannot run the existing user-isolation model — choosing it means starting a "no-page-table port" that silently drops the C-02 core guarantee. Not the first bench target.

### Verified facts (official source)

Source: the official Sipeed Wiki page "Lichee RV - Nezha CM" (wiki.sipeed.com/hardware/zh/lichee/RV/RV.html, version 2026-12-17).

| Fact | Content | Meaning for DONos |
|---|---|---|
| Correct SKU | **Lichee RV (Nezha CM core module)**, with a Dock or 86 Panel carrier | the first version of this document wrongly named "LicheePi Zero (D1s)" — a different product line; corrected |
| SoC | Allwinner D1, XuanTie C906, 1 GHz | RV64 ✓, MMU/Sv39 ✓ |
| Memory | 512 MB DDR3 on the core module | far beyond the kernel's needs |
| Boot media | TF-card slot (officially tested to 1 TB), FEL button for download mode | BootROM → OpenSBI (T-Head D1 branch) on the TF card → boot.S |
| USB | Type-C OTG (USB0) + USB Host | power plus optional debugging |
| System images | Tina Linux / Debian / YoC RTOS | the official BSP contains an OpenSBI build |
| Flashing flow | PhoenixCard (Windows) + TF card in "boot card" mode; the boot log shows `BOOT0 is starting` (BootROM → BOOT0 → …) | official [flash.html](https://wiki.sipeed.com/hardware/zh/lichee/RV/flash.html) |
| OpenSBI build convention | mainline OpenSBI supports the T-HEAD C9xx (including the C906) via the **generic platform**: `CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic make`; the generic platform is FDT-driven | mainline OpenSBI `docs/platform/thead-c9xx.md` (github.com/riscv-software-src/opensbi) |

### Still unverified (must be closed before ordering; never write "supported" for an unverified item)

| Item | Why it matters | Status |
|---|---|---|
| DRAM base and OpenSBI jump address | QEMU virt's DRAM starts at 0x80000000; the D1's DRAM starts elsewhere (community consensus: **0x40000000**) — the 0x80000000 values hard-coded in `linker.ld`, `mmu.c` and `user.c` must become board parameters | community-consistent; the D1 manual itself was not directly reachable (linux-sunxi.org down), upgrade to verified once checked against the manual |
| UART base/clock/pin mux | currently 0x10000000 (QEMU virt); community consensus puts sunxi UARTs around **0x02500000** | same: verify against the D1 manual and the pin-mux table |
| OpenSBI fw_dynamic loading/jump convention after BOOT0 | boot.S assumes S-mode entry (a0=hartid, a1=dtb); the D1 chain is BootROM → BOOT0 → OpenSBI → boot.S | verified down to "generic platform + FDT"; the fw_dynamic/BOOT0 handover needs the actual BSP build |
| GPIO/PWM/I²C pin-mux table | concrete pins for the AS5600 (I²C) and the PWM output | needs the pin-mux table |

## 3. Procurement list (budget 100 RMB for board/driver/encoder)

| Item | Recommendation | Role | Ref. price |
|---|---|---|---|
| Board | Sipeed **Lichee RV** (Nezha CM core module, Allwinner D1 / C906, 512 MB DDR3; preferably with the Dock carrier) | runs the DONos riscv64 release image | confirm with local sellers (the first version of this document wrongly named "LicheePi Zero"; corrected per the official Wiki) |
| USB-UART | CH340/CP2102 dongle | brain link (brain_link over a PC serial port) | ~3–8 RMB |
| Driver (brushed DC) | TB6612FNG module | PWM + direction, dual channel | ~5–8 RMB |
| Driver (stepper) | ULN2003 (28BYJ-48) or A4988 | pulse/half-step drive | ~3–10 RMB |
| Encoder | AS5600 magnetic encoder (I²C) | position feedback (magnet ring on shaft) | ~10–15 RMB |
| Misc | jumper wires/headers/breadboard | wiring | ~5 RMB |

Budget reading:

- If the motor **already has** a hall/optical encoder: drop the AS5600, total ~107–122 RMB, close to budget;
- With an external AS5600: ~120–135 RMB, 20–35 over;
- Ways back inside budget: sale/bare-board pricing, or defer the encoder to a second order. **Do not** switch to an MMU-less chip just to fit the budget — that silently discards the accepted isolation and protection semantics.

(Prices are typical ranges; confirm with local sellers before ordering. This document does not bind to any shop.)

Motor type is the **only open item** for driver selection: brushed DC → TB6612FNG; stepper → one of the two above; BLDC (ESC + protocol) is out of scope for this phase. Confirm the motor type before ordering.

## 4. Software porting work (a board layer)

The release image runs on QEMU virt; real silicon needs a board layer — semantic code stays untouched:

| Task | Content | Size |
|---|---|---|
| New `arch/riscv64/board/` layer | UART base/clock, CLINT or SBI timer, GPIO/PWM pin map | small (mostly constants plus a little init) |
| Boot path | D1s BootROM → OpenSBI (T-Head D1 branch) in SPI flash → `boot.S`; flashing flow | medium (first flash-and-boot debugging dominates) |
| `console.c` | UART base becomes a board macro; add baud/divisor init | small |
| `trap.c` timer | keep SBI TIME (same path as QEMU) if possible; fall back to direct CLINT if not | small |
| PWM/driver interface | `motion_device_ops_t.set_velocity`: duty-cycle to speed; AS5600 `sample_at`: angle to position | medium (unit conversion stays in the device layer per decision 35) |
| I²C (AS5600) | bit-bang or hardware I²C driver | medium |

Semantic code (base/, kernel/task.c, kernel/brainlink.c) takes **zero changes** — that is the point of the layering: the device becomes real, the mechanism does not move.

## 5. Bench acceptance steps (the hardware counterparts of the QEMU evidence)

| # | Scenario | Pass criterion |
|---|---|---|
| B-01 | Boot | release image starts from flash, live loop runs, serial interactive |
| B-02 | Brain accepts | brain_link.py accepts a target over the real serial link (ACCEPT) |
| B-03 | Autonomy after disconnect | with the brain gone, the motor reaches the target and stops on its own |
| B-04 | Stop confirmation | done is reported only on fresh post-request zero-speed encoder feedback |
| B-05 | Stall | hold the motor shaft by hand; stall protection aborts and logs |
| B-06 | Feedback loss | pull the magnet ring/cut the encoder line; task aborts without faking "stopped" |
| B-07 | Travel limit | measured position beyond the soft limit aborts locally |
| B-08 | Retry | reconnect after disconnect and re-send the same request; no repeat motion |
| B-09 | Partial frame | partial frame then disconnect-reconnect; nothing accepted, link recovers |
| B-10 | Reboot | power cycle: recognised as a new session; no automatic task resume (A-12 semantics) |
| B-11 | Timing | record fault trigger → stop request → driver accepted → feedback confirmed |
| B-12 | Boundary statement | report stopping distance/remaining travel as input for later safety design |

## 6. Evidence and sign-off

For each scenario keep: the serial log (brain_link serial log), video or photos, and measurements. Once all pass, record the bench results and remaining limitations in the CHANGELOG; only then may DONos "done" reports be bound to the physical facts of a real motor.
