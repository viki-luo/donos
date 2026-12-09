# Microkernel iteration baseline

Measured at commit `ab92690` (working tree may be dirty; see the report). `tools/kernel-size.sh` always rebuilds both images into a temporary directory with fixed configuration `SELFTEST=0 BRAIN=minimal DRIVERS=none FAULT_TEST= BOOT_TRACE=` and never reuses old artifacts; the report (`build/kernel-baseline-report.txt`) records commit, dirty state, toolchain versions and each image's SHA-256. **Recording a digest binds a number to an artifact; it does not prove two builds are byte-identical** — a reproducible-build claim would require two independent builds with compared digests. `make check-size` rechecks the default build budgets.

## Source

| Scope | Lines | Meaning |
|---|---:|---|
| `base/base.c` | 187 | Base concerned only with wires and motion primitives |
| `base/base.c + fixed.c + object.c + quat.c` | 2,098 | Base, object side and fixed-point runtime |
| `base/bench.c + base/verify.c` | 2,312 | Evidence code excluded from release images |
| `kernel/` | 0 | Microkernel mechanisms not implemented |
| `user/` | 0 | No user-mode brains, drivers or services yet |
| `arch/` | 2,356 | Boot, traps, clocks, MMU and other platform code for both architectures |

Base runtime excludes public headers, `brain/`, the monitor, device adapters and platform code. Future comparisons must report these scopes separately: the whole project is not the base, and required OS mechanisms must not be stripped to preserve a superficially small microkernel.

## Release images

Current `tools/size.sh` results on the freshly rebuilt images:

| Metric | x86_64 | riscv64 |
|---|---:|---:|
| Load image | 155,668 B | 90,200 B |
| Static RAM | 131,072 B | 135,168 B |
| Reserved stack | 65,536 B | 69,544 B |
| Budget failures | 0 | 0 |

These are whole-firmware measurements, including boot, MMU, serial, PCI, the monitor and the minimal demonstration brain. They are not memory used solely by the 187-line base. Future microkernel mechanisms and user services require separate budgets; excluding tests or required isolation cannot be presented as zero growth.

## Current capability boundary

Implemented: motion primitives, hot-plug, frames, independent measurements, feedback freshness, device receipts, timed motion and stop confirmation, plus host and dual-architecture QEMU gates.

Not implemented: user mode, independent address spaces, execution contexts, scheduling, controlled IPC, capability authority, driver timeout isolation or real-hardware acceptance. Zero lines in `kernel/` and `user/` is a fact about the starting point, not evidence of a completed microkernel.
