# Real single-axis bench acceptance plan (P3)

[中文](hardware-bench.md)

## 1. Goal and boundary

On a real controller board + motor + driver + encoder, validate the core promises already proven under QEMU on the software side:

- after the brain (an external host program) disconnects, DONos autonomously completes an accepted "reach target position and stop" task;
- stall, feedback loss and travel-limit hits trigger local protection that aborts first;
- stop request and stop confirmation stay separate; "stopped" is never faked.

Boundary: this plan excludes electrical safety certification, certified e-stop hardware design, and power-loss holding (brake) selection; those are follow-on designs that need the bench data as input.

**Current completion status (2026-12-18)**: the QEMU-side evidence chain (kernel, preemption — including a register-level regression for the timer-preemption path — scheduling, task semantics, release-image acceptance) is complete and gated by CI; the hardware side has **not started**. **Route decision (2026-12-18): the user chose the pure-software route — the hardware procurement list is frozen, and this document is kept as input for a future hardware route**; the procurement list and the unverified list in section 3 will not be updated until a hardware route restarts.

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
| Boot media | TF-card slot (officially tested to 1 TB), FEL button for download mode | unified boot chain: BootROM → BOOT0 → mainline OpenSBI (generic) → boot.S |
| USB | Type-C OTG (USB0) + USB Host | power plus optional debugging |
| System images | Tina Linux / Debian / YoC RTOS | the official BSP contains an OpenSBI build |
| Flashing flow | PhoenixCard (Windows) + TF card in "boot card" mode; the boot log shows `BOOT0 is starting` (BootROM → BOOT0 → …) | official [flash.html](https://wiki.sipeed.com/hardware/zh/lichee/RV/flash.html) |
| OpenSBI build convention | mainline OpenSBI supports the T-HEAD C9xx (including the C906) via the **generic platform**: `CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic make`; the generic platform is FDT-driven | mainline OpenSBI `docs/platform/thead-c9xx.md` (github.com/riscv-software-src/opensbi) |
| **DRAM base 0x40000000** | mainline Linux DTS `sunxi-d1s-t113.dtsi`: `mbus: dram-controller@3102000 { dma-ranges = <0 0x40000000 0x80000000> }` (2 GB window) | differs from QEMU virt's 0x80000000 — board/d1 parameterized accordingly |
| **UART0 base 0x02500000 and register geometry** | same DTS: `uart0: serial@2500000` with `reg-io-width = <4>`, `reg-shift = <2>` (DW_apb_uart, 32-bit access, offset<<2); UART1–5 at 0x02500400..0x02501400 | **key porting fact**: changing the base alone is not enough — console.c is now parameterized via `BOARD_UART_IO_WIDTH/REG_SHIFT` (qemu_virt=1/0, d1=4/2) |
| **Sv39 / isa** | same DTS: the C906 node declares `mmu-type = "riscv,sv39"`, `riscv,isa = "rv64imafdc"` | the section-2 architecture constraint upgraded from community consensus to verified |
| Console 115200n8 (uart0@PB8/PB9) | Nezha board DTS: `chosen { stdout-path = "serial0:115200n8" }`, `aliases { serial0 = &uart0 }`, `&uart0 { pinctrl-0 = <&uart0_pb8_pins> }` | brain-link baud rate and UART landing point |
| I²C2 = 0x02502800 (PB0/PB1, enabled on Nezha) | Nezha board DTS: `&i2c2 { pinctrl-0 = <&i2c2_pb0_pins>; status = "okay" }`; SoC dtsi `i2c2: i2c@2502800` | candidate landing point for the AS5600 |
| PLIC = 0x10000000 | SoC dtsi: `plic: interrupt-controller@10000000` | collides with QEMU virt's UART address — the address maps really are different; board parameterization is a necessity, not polish |
| timer = 0x02050000; pinctrl = 0x02000000; CCU = 0x02001000 | SoC dtsi (`timer@2050000`, `pinctrl@2000000`, `clock-controller@2001000`) | inputs for the later timer path and pin-mux work |

### Still unverified (must be closed before ordering; never write "supported" for an unverified item)

| Item | Why it matters | Status |
|---|---|---|
| PWM controller base and register model | the exit for motor speed commands (`set_velocity` duty cycle) | mainline DTS has no PWM node yet (Nezha comment: "PWM controller is not yet supported"); needs the D1 manual |
| OpenSBI fw_dynamic loading/jump convention after BOOT0 | boot.S assumes S-mode entry (a0=hartid, a1=dtb); the D1 chain is BootROM → BOOT0 → OpenSBI → boot.S | verified down to "generic platform + FDT"; the fw_dynamic/BOOT0 handover needs the actual BSP build |
| GPIO/PWM pin-mux table | concrete pins for the PWM output (I²C already verified) | needs the pin-mux table |

## 3. Procurement list (budget 100 RMB for board/driver/encoder)

Unit prices below are typical ranges **for magnitude estimation only**; actual purchasing follows the quote at order time. This document makes no total-price promise.

| Item | Recommendation | Role | Unit-price magnitude |
|---|---|---|---|
| Board | Sipeed **Lichee RV** (Nezha CM core module, Allwinner D1 / C906, 512 MB DDR3; preferably with the Dock carrier) | runs the DONos riscv64 release image | quote pending (the first version wrongly named "LicheePi Zero"; corrected per the official Wiki) |
| USB-UART | CH340/CP2102 dongle | brain link (brain_link over a PC serial port) | ~3–8 RMB |
| Driver (brushed DC) | TB6612FNG module | PWM + direction, dual channel | ~5–8 RMB |
| Driver (stepper) | ULN2003 (28BYJ-48) or A4988 | pulse/half-step drive | ~3–10 RMB |
| Encoder | AS5600 magnetic encoder (I²C) | position feedback (magnet ring on shaft) | ~10–15 RMB |
| Misc | jumper wires/headers/breadboard, magnet & mount, current-limited supply | wiring and safety | ~5–15 RMB |

Budget principles (no totals):

- the controller module alone may already approach or exceed the 100 RMB budget — **whether to buy depends on the actual quote and on the route decision (step 2)**;
- if the motor **already has** a hall/optical encoder, drop the AS5600;
- **do not** switch to an MMU-less chip just to fit the budget — that silently discards the accepted isolation and protection semantics.

Motor type is the **only open item** for driver selection: brushed DC → TB6612FNG; stepper → one of the two above; BLDC (ESC + protocol) is out of scope for this phase. Confirm the motor type before ordering.

## 4. Software porting work (a board layer)

The release image runs on QEMU virt; real silicon needs a board layer — semantic code stays untouched:

| Task | Content | Status |
|---|---|---|
| Board parameterization (C1) | `BOARD ?= qemu_virt` (default, every address identical, both-arch regression green); `board/d1/board.h` is an **experimental stub**: it only proves the addresses can be swapped and compiled — unverified against the manual, never run, **not counted toward bench completion** | parameterization done; d1 values pending the manual |
| Acceptance tool (D) | brain_link.py real-UART transport implemented, QEMU path regression green; **physical serial timing, reset and reconnect flows unverified** (today's `wait_live` depends on the boot banner; a board that is already running needs a reset/reconnect flow — tooling to be added) | code ready; unverified on hardware |
| Boot path | BootROM → BOOT0 (TF card) → OpenSBI (mainline, `PLATFORM=generic`) → `boot.S`; flashing with PhoenixCard | pending hardware |
| Clock/timer | `ARCH_TIME_HZ` (fixed at QEMU's 10 MHz today) and the tick width must be parameterized per the D1 manual | not started |
| `console.c` | UART base already board-parameterized (`BOARD_UART_BASE`); init (baud/divisor) and the D1 register model to be implemented | partially done |
| PWM/driver interface | `motion_device_ops_t.set_velocity`: duty-cycle to speed; AS5600 `sample_at`: angle to position | not started |
| I²C (AS5600) | bit-bang or hardware I²C driver | not started |
| Power-on safety | PWM/direction/driver-enable held safe across reset, reboot and serial loss | not started |

**Accurate wording for "semantic code takes zero changes"**: `base/` stays untouched; `kernel/task.c` and `kernel/brainlink.c` were finalized and accepted in the pre-bench safety overhaul (persistent stop re-issue, axis held until the stop is confirmed) — later porting touches only the board layer and the device layer, never the semantics again.

## 5. Bench acceptance steps (the hardware counterparts of the QEMU evidence)

| # | Scenario | Pass criterion |
|---|---|---|
| B-01 | Boot | release image starts from flash, live loop runs, serial interactive |
| B-02 | Brain accepts | brain_link.py accepts a target over the real serial link (ACCEPT) |
| B-03 | Autonomy after disconnect | with the brain gone, the motor reaches the target and stops on its own |
| B-04 | Stop confirmation | done is reported only on fresh post-request zero-speed encoder feedback |
| B-05 | Stall | a fixture applies a controlled load (current-limited supply + independent power cut); protection aborts within its deadline and holds the zero command |
| B-06 | Feedback loss | pull the magnet ring/cut the encoder line; task aborts without faking "stopped" |
| B-07 | Travel limit | measured position beyond the soft limit aborts locally |
| B-08 | Retry | reconnect after disconnect and re-send the same request; no repeat motion |
| B-09 | Partial frame | partial frame then disconnect-reconnect; nothing accepted, link recovers |
| B-10 | Reboot | power cycle: recognised as a new session; no automatic task resume (A-12 semantics) |
| B-11 | Timing | record fault trigger → stop request → driver accepted → feedback confirmed |
| B-12 | Boundary statement | report stopping distance/remaining travel as input for later safety design |

## 6. Evidence and sign-off

For each scenario keep: the serial log (brain_link serial log), video or photos, and measurements. Once all pass, record the bench results and remaining limitations in the CHANGELOG; only then may DONos "done" reports be bound to the physical facts of a real motor.
