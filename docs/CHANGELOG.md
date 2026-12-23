# 变更记录 / Changelog

本项目所有重要变更都将记录于此。
所有变更遵循 [Keep a Changelog](https://keepachangelog.com/) 格式，
版本号遵循 [语义化版本 / Semantic Versioning](https://semver.org/)。

*All notable changes to this project are documented here, following [Keep a Changelog](https://keepachangelog.com/) and [Semantic Versioning](https://semver.org/).*

---

## [Unreleased] / 未发布

### Fixed / 修复

- **评审修复（C-04 首版四处边界缺陷，按评审结论逐项落实）**：评审发现四处问题并全部修复——**(1) P1 发送失败清空调用方输入缓冲**：`kernel/syscall.c` 在 `kernel_endpoint_send()` 返回后无条件把 `input_ptr` 的 144 字节清零，失败路径（队满 E_AGAIN / 权限 E_PERMISSION / 校验 E_INVAL）也清——用户在发送失败后丢失原消息、无法重试。现在输入缓冲保持原样（ABI 只要求完整 copy-in 后校验与提交，从未规定擦除）。**(2) P1 公共 ABI 头与实现队列上限分叉**：`DONOS_ABI_QUEUE_MAX` 仍是 64，实现与文档已是 16（首版静态 FIFO 剪裁）——调用方按 64 构造会得到 E_INVAL。公共头改为 16 并注明「首版静态上限」，`endpoint.h` 加 `_Static_assert` 防止再次分叉。**(3) P2 用户缓冲指针未强制 8 字节对齐**：ABI §5 要求 8 字节对齐但实现只查范围和长度——现在 `user_stack_buf()` 拒绝未对齐指针（E_INVAL），把危险推迟到自然对齐访问处的问题在入口截断。**(4) P2 死世代句柄误报 E_INVAL**：`handle_lookup()` 把格式非法与世代不匹配混在一起返回 E_INVAL——现在区分：格式非法（0 / 超 INT64_MAX / 槽越界 / 世代 0）返回 E_INVAL，槽位退休或世代不匹配返回 **E_DEAD**（ABI §4「死世代 E_NO_WIRE/E_DEAD」首次可达）。新增 **C-04b 内核级测试块（22 项断言，双架构全绿）**：容量 1/16/4 受理、0 与 17 拒绝、flags!=0 拒绝、owner==0 拒绝、非创建者发送/等待 E_PERMISSION、死世代 send/wait E_DEAD、endpoint 0 E_INVAL、队满 E_AGAIN×2 且不推进序号、出队 sequence=1、FIFO 两条按序出队且序号 1/2、清空后 E_AGAIN、非法版本拒绝 E_INVAL 且**输入缓冲逐字节不变**、合法发送同样不动输入缓冲（copy-in 语义）。注意：测试块全部使用显式字节循环（freestanding 无 libc memcpy，`base/object.c` 早有此教训）。双架构 QEMU 自检：riscv64 373 项 / x86_64 391 项，全 failures = 0。ABI 文档（中英）同步补对齐强制、E_DEAD 语义与输入缓冲不变性。
  / **Review fixes (four boundary defects in the C-04 first version, each applied per the review)**: the review found four issues, all fixed — **(1) P1 a refused send cleared the caller's input buffer**: `kernel/syscall.c` unconditionally zeroed the 144 bytes at `input_ptr` after `kernel_endpoint_send()` returned — including the failure paths (queue-full E_AGAIN / permission E_PERMISSION / validation E_INVAL) — so a user lost the original message on a refused send and could not retry. The input buffer now stays untouched (the ABI only requires validate-after-full-copy-in; it never specified erasure). **(2) P1 public ABI header diverged from the implementation's queue cap**: `DONOS_ABI_QUEUE_MAX` still said 64 while the implementation and docs said 16 (the first-version static FIFO trim) — a caller building against 64 got E_INVAL. The public header is now 16 with a note that it is the first-version static bound, and `endpoint.h` adds a `_Static_assert` so they cannot diverge again. **(3) P2 user-buffer pointers were not 8-byte-aligned as required**: ABI §5 requires 8-byte alignment but the implementation only checked range and length — `user_stack_buf()` now refuses unaligned pointers (E_INVAL), truncating at the entry a hazard that would otherwise surface later at a naturally-aligned access. **(4) P2 stale-generation handles mis-reported E_INVAL**: `handle_lookup()` conflated malformed handles with generation mismatches — now distinguished: malformed (0 / above INT64_MAX / slot out of range / generation 0) returns E_INVAL, while a retired slot or a generation mismatch returns **E_DEAD** (ABI §4 "dead generations E_NO_WIRE/E_DEAD" is reachable for the first time). A new **C-04b kernel-level test block (22 assertions, green on both architectures)**: capacities 1/16/4 accepted, 0 and 17 refused, flags!=0 refused, owner==0 refused, non-creator send/wait E_PERMISSION, stale-generation send/wait E_DEAD, endpoint 0 E_INVAL, queue-full E_AGAIN twice without advancing the sequence, dequeue sequence=1, FIFO two messages dequeued in order with sequences 1/2, drained E_AGAIN, invalid version refused E_INVAL with the **input buffer byte-for-byte unchanged**, and an accepted send also leaves the input buffer intact (copy-in semantics). Note: the test block uses explicit byte loops throughout (freestanding has no libc memcpy — the lesson `base/object.c` recorded earlier). Dual-architecture QEMU self-test: riscv64 373 / x86_64 391 assertions, every failures line 0. ABI docs (zh/en) updated with the alignment enforcement, the E_DEAD semantics and the input-buffer invariant.
：`sample()` 的路径此前直接复制设备姿态，未走与 `object_set_state()` 相同的单位四元数校验，于是 `rotate3()` 拿一个被放大的姿态去旋转速度，子物件的世界速度无声地错掉（实测一个非单位姿态让子物件速度由 −1 变成 −7）。现在失败的姿态使**整次采样**失败：保留上一份实测与最后成功时间，错误姿态不会进入物件状态。`tools/falsify-audit-fixes.sh` 注入“跳过姿态校验”的变异体，断言回归测试变红
  / **a device-reported non-unit quaternion corrupted frame resolution**: the `sample()` path copied the device orientation without the unit-quaternion check used by `object_set_state()`, so `rotate3()` rotated velocities with an amplified pose and a child's world velocity silently changed (a bad pose turned −1 into −7). A rejected pose now fails the **whole sample**: the previous measurement and its success time are preserved and the bad pose never enters object state. `tools/falsify-audit-fixes.sh` injects a pose-unchecked mutant and requires the regression to turn red
- **`fixed_atan2()` 在 `INT64_MIN` 上有符号溢出**：`x < 0` 分支直接计算 `-x`，而 `-INT64_MIN` 不可表示。现在归一到可表示范围后才继续；实测 `atan2(0, INT64_MIN)` 落在 −π，残差 75571（约 1.7e‑5 rad，符合 Q32.32 精度）。同理列入回归
  / **signed overflow in `fixed_atan2()` at `INT64_MIN`**: the `x < 0` branch negated directly, and `-INT64_MIN` is not representable. The boundary is normalised first; `atan2(0, INT64_MIN)` now returns −π with a residual of 75571 (about 1.7e-5 rad). Covered by the same regression
- **反向安装的适配器在 `INT64_MIN` 上直接取负**：`invert` 分支在进入 checked 算术层之前就 `-value`，绕过了所有保护。新增 `fixed_neg_checked()`，车轮与关节的全部反向点都改为拒绝而不是取负；被拒的换算同时保证不留下 wrapped 输出
  / **inverted adapters negated `INT64_MIN` directly**: the `invert` branches negated before the checked layer, bypassing every guard. A new `fixed_neg_checked()` refuses instead of negating at every point, and a refused conversion leaves no wrapped output
- **更换设备后仍保留旧设备的“反馈确认停止”**：`timed_active()` 不含 `CONFIRMED_STOP`，于是设备替换不会中断一次已完成的停止确认。实测新设备尚未产生任何有效采样时，状态仍显示旧电机证明的已停止。现在设备挂接/替换/摘除都会同时清空停止确认，新设备不再继承旧设备的物理结论
  / **a confirmed stop survived a device change**: `timed_active()` excluded `CONFIRMED_STOP`, so a device replacement did not interrupt a finished stop confirmation. The new device — which had never produced a valid sample — inherited the previous motor's proof of rest. Attaching/replacing/detaching a device now clears the stop confirmation, so no physical conclusion is inherited

### Added / 新增

- **C-04c 后续：两个 waiter 唤醒与端点消失的确定性解析（C-04e/C-04f）**：清单 2.3 剩余两项回归。C-04e：两个上下文各自对一个各自所有的端点挂起等待（当前仅创建者可等待——同一端点两个 waiter 是待第 3 优先级 capability 权限模型后的场景），send + wake 到 ep_a 后断言 y1 被唤醒、y2 不得误唤醒；单条消息只分配给 y1（payload 与 sequence=1 完整保留、队空），y2 保持 WAITING 直到 deadline，到期交付 E_TIMEOUT——都验证「只唤醒一个，另一个继续等待」。C-04f：真实 syscall park 一个等待者后用 `kernel_endpoint_reset_for_test()`（测试专用，产品尚无 revoke API）模拟端点消失/世代失效，断言 waiter 退出后 `preempt` 返回槽收到 E_DEAD、内核表仍可用。机制层上下文未进入用户态（无 preempt 帧可恢复），块结束按 `kernel_ctx_exit` 语义手动退役（状态清理 + `arch_user_ctx_free`）。双架构 QEMU：两块共 12+5 项断言全绿、`kernel failures = 0`；自检预算按本地实测上调（x86 412 KiB / rv 330 KiB，本地 clang 23 实测 load 413,716 / 334,008）。
  / **Follow-up to C-04c: deterministic two-waiter wake and endpoint-loss resolution (C-04e/C-04f)**: the two remaining rows of checklist section 2.3. C-04e: two contexts each park waiting on an endpoint they own (today only the creator can park — two waiters on one endpoint is a scenario for the capability-permission model, priority 3); after send + wake to ep_a, y1 is woken while y2 must not be; the single message is delivered to y1 only (payload and sequence=1 fully kept, queue drained), y2 keeps waiting until its deadline and is then resolved with E_TIMEOUT — all asserting "only one of the two waiters wakes, the other keeps waiting". C-04f: a real syscall-parked waiter is subject to `kernel_endpoint_reset_for_test()` (test-only; the product has no revoke API) simulating endpoint loss/generation invalidation; the waiter exits with E_DEAD in its return-register slot and the kernel table remains usable. Mechanism-level contexts never enter user mode (no preempt frame to resume), so the block retires them manually at the end with the same semantics as `kernel_ctx_exit` (state cleanup + `arch_user_ctx_free`). Dual-arch QEMU: both blocks green (12+5 assertions), `kernel failures = 0`; selftest budgets raised per local measurement (x86 412 KiB / rv 330 KiB, local clang 23 measured load 413,716 / 334,008).
- **C-04 第二阶段：WAITING park/wake 阻塞 wait**：`kernel/context.h` 新增 `KERNEL_CTX_WAITING` 上下文状态与等待记录字段（`wait_endpoint`/`wait_deadline_ns`/`wait_output_va`/`wait_output_size`），`kernel/context.c` 新增 `kernel_ctx_wait_prepare()`/`kernel_ctx_wait_park()`/`kernel_ctx_wake_endpoint()`：ENDPOINT_WAIT 在空队列 + `timeout_ns>0` 时先完成全部参数/权限/缓冲校验（失败不进入 WAITING），再保存等待记录并经 `ctx_preempt_to_boot` 切回调度器；调度轮转每轮先 resolve WAITING 与 READY-with-waiter——**已有消息优先于 deadline**（消息到达即交付 0，到期才交付 E_TIMEOUT），copyout 失败返回 E_INVAL 且不消费消息、成功后才 consume；真实结果写回保存的用户返回寄存器槽（x86 `preempt[0]`、riscv `preempt[8]`），内部哨兵 `DONOS_E_BLOCKED`（-100，仅内核内部）绝不出 ABI。`kernel/endpoint.c` 拆出 `kernel_endpoint_ready/peek/consume`（peek 不消费、consume 单独出队），并提供测试隔离用的 `kernel_endpoint_reset_for_test()`（产品无 reset API）；ENDPOINT_SEND 成功后 `kernel_ctx_wake_endpoint()` 唤醒匹配 WAITING。架构接线：x86 `syscall_arch.c` 收到 BLOCKED 调 `kernel_ctx_wait_park()`；riscv `trap.c` **先 `csrw sepc, sepc+4` 再 park**——否则恢复后重复 ecall（实测教训）。新增 C-04c（timeout→E_TIMEOUT）与 C-04d（send 唤醒→返回 0 + 完整消息）内核级探针，两者用 reset_for_test 隔离。本地双架构 QEMU 全绿、kernel failures = 0；预算按 CI 实测上调：selftest x86 396 KiB / rv 316 KiB，release x86 256 KiB（实测 258,068，WAITING 是编入发布镜像的产品机制）。GitHub 双绿：Build run 51238729690 / QEMU run 51238729581，无注解。
  / **C-04 phase 2: WAITING park/wake blocking wait**: `kernel/context.h` adds the `KERNEL_CTX_WAITING` context state and wait-record fields (`wait_endpoint`/`wait_deadline_ns`/`wait_output_va`/`wait_output_size`); `kernel/context.c` adds `kernel_ctx_wait_prepare()`/`kernel_ctx_wait_park()`/`kernel_ctx_wake_endpoint()`. ENDPOINT_WAIT with an empty queue and `timeout_ns>0` completes all parameter/authority/buffer validation first (a failure never enters WAITING), then saves the wait record and switches back to the scheduler via `ctx_preempt_to_boot`. Each scheduler rotation resolves WAITING and READY-with-waiter — **a queued message beats the deadline** (a delivered message returns 0; only expiry returns E_TIMEOUT), a failed copyout returns E_INVAL without consuming the message, and only a successful delivery consumes it. The real result is written into the saved user return register slot (x86 `preempt[0]`, riscv `preempt[8]`); the internal sentinel `DONOS_E_BLOCKED` (-100, kernel-internal only) never crosses the ABI. `kernel/endpoint.c` gains `kernel_endpoint_ready/peek/consume` (peek does not consume; consume dequeues separately) and a test-isolation `kernel_endpoint_reset_for_test()` (no reset API in product); ENDPOINT_SEND success calls `kernel_ctx_wake_endpoint()` to wake a matching WAITING context. Architecture wiring: x86 `syscall_arch.c` calls `kernel_ctx_wait_park()` on BLOCKED; riscv `trap.c` **must `csrw sepc, sepc+4` before parking** — otherwise the resumed context repeats the ecall (a measured lesson). New kernel-level probes C-04c (timeout→E_TIMEOUT) and C-04d (send wake→returns 0 with the full message), both isolated with reset_for_test. Local dual-arch QEMU all green, kernel failures = 0; budgets raised per CI measurements: selftest x86 396 KiB / rv 316 KiB, release x86 256 KiB (measured 258,068 — WAITING is product mechanism compiled into the release image). GitHub green: Build run 51238729690 / QEMU run 51238729581, zero annotations.
- **C-04 最小端点机制：端点表、世代句柄与 FIFO**：`kernel/endpoint.c` 实现固定容量端点表（4 个槽）：创建返回世代句柄（世代从 1 递增、永不复用、世代耗尽退休），容量 1..16、flags 必须为 0（拒绝）；send 校验完整消息头（abi_version/size_bytes/source==0/sequence==0/kind<=1/destination==endpoint）后按每端点 FIFO 入队，成功时内核回填消息的 `source=sender` 与从 1 递增的 `sequence`——入队成功。用户指针校验：`input_ptr`/`output_ptr` 为栈页内 144 字节消息缓冲，内核经用户页别名（VA 范围检查 + 池地址换算）校验；wait 为单次队列检查，队空 E_AGAIN、不睡眠。权限：首版仅创建者可读可写，跨上下文权限与 IPC 其余语义未实现。`kernel/syscall.c` 接入三个端点调用（create/send/wait），motion_apply/object_read 仍诚实返回 E_NOSYS（需设备能力检查）。双架构 QEMU 自检新增 5 项端点断言全绿（创建返回句柄、send 受理、wait 出队、sequence 回填为 1、不存在句柄 wait 返回 E_INVAL）：riscv64 346 项、x86_64 364 项，全 failures = 0。ABI 文档（中英）同步补 endpoint 语义与实现状态。
  / **C-04 minimal endpoint mechanism: endpoint table, generational handles, FIFO**: `kernel/endpoint.c` implements a fixed-capacity endpoint table (4 slots): create returns a generational handle (generation from 1, never reused, retired when exhausted); capacity 1..16 with flags must be 0 (rejected); send validates the complete message header (abi_version/size_bytes/source==0/sequence==0/kind<=1/destination==endpoint) then enqueues into the per-endpoint FIFO, backfilling the message's `source=sender` and the per-endpoint sequence from 1 on success. Pointer validation: input_ptr/output_ptr are 144-byte message buffers in the user stack page, validated by the user-page alias (VA range check plus pool-address translation); wait is a single queue check (E_AGAIN when empty, never sleeps). Authority: first version only the creator may read/write; cross-context authority and the rest of IPC remain unclaimed. `kernel/syscall.c` wires the three endpoint calls (create/send/wait); motion_apply/object_read still honestly return E_NOSYS (need device capability checks). Five endpoint assertions per architecture are green under QEMU self-test (handle returned, send accepted, wait dequeued, sequence backfilled as 1, wait on a nonexistent endpoint returns E_INVAL): riscv64 346, x86_64 364, every failures line 0. ABI docs (zh/en) are updated with the endpoint semantics and implementation status.
- **执行上下文与系统调用入口（C-01）**：新增 `kernel/` 机制层。`kernel/context.c` 实现固定容量的执行上下文表：创建、协作式切换、退出状态查询，句柄为全局单调计数器、任何存活句柄绝不重复（创建时还拒绝与存活上下文重叠的栈区间），退出路径不触碰物件表（契约 §5）；`arch/x86_64/context.asm` 与 `arch/riscv64/context.S` 提供统一 13 槽 callee-saved 寄存器保存/恢复原语，首次切入经 trampoline 隐式 `exit(0)`。`kernel/syscall.c` 派发 8 个 ABI 调用号：`time_read`/`yield`/`exit` 已实现，`motion_apply`/`object_read`/`endpoint_*` 在 C-02/C-04/IPC 落地前**诚实返回 `E_NOSYS`**，绝不假装成功。x86_64 把 IDT[0x80] 指向专用 `isr_syscall` 存根，复用 ISR 帧、按 ABI 从帧中提取 RAX/RDI…R9 并写回 RAX；riscv64 在 `trap_dispatch` 加入 scause 8（U 态 ecall）分支、返回 `sepc+4`。双架构 QEMU 自检 `kernel_verify.c` 共 54 项断言全绿（x86_64 33、riscv64 21）：x86_64 验证 `int 0x80` 的 `E_NOSYS`、六个保留寄存器逐位不变、单调时间、上下文 `exit(42)`/隐式 `exit(0)`/句柄不复用/容量上限；riscv64 验证上下文切换与退出，并**如实标注系统调用入口待 C-02**——S 态 `ecall` 是 SBI 调用，被 OpenSBI 在 M 态拦截，永远到不了 `stvec`，只有 U 态 ecall 才穿过陷阱。`check-single-core` 把 `kernel/` 纳入并发原语扫描。发布镜像 x86_64 增长 4,096 字节（155,668→159,764，预算内），自检镜像预算按页对齐上调 32 KiB；保留寄存器探针独立为汇编存根（不再依赖编译器是否在内联汇编前保存 callee-saved），自检改在基准之前运行，使慢速 CI 的 60 秒窗口不会截断 C-01 输出
  / **execution contexts and syscall entry (C-01)**: a new `kernel/` mechanism layer. `kernel/context.c` implements a fixed-capacity context table — create, cooperative switch, exit-status query — where the handle is a globally unique monotone counter (never reused, and overlapping stack ranges are rejected at creation), and the exit path never touches the object table (contract §5). `arch/x86_64/context.asm` and `arch/riscv64/context.S` provide a unified 13-slot callee-saved save/restore primitive with a first-entry trampoline that turns a plain return into `exit(0)`. `kernel/syscall.c` dispatches the 8 ABI numbers: `time_read`/`yield`/`exit` are implemented; `motion_apply`/`object_read`/`endpoint_*` **honestly return `E_NOSYS`** until C-02/C-04/IPC land, never pretending success. x86_64 points IDT[0x80] at a dedicated `isr_syscall` stub that reuses the ISR frame, extracts RAX/RDI…R9 per ABI and writes RAX back; riscv64 adds an scause 8 (U-mode ecall) branch to `trap_dispatch` returning `sepc+4`. The dual-arch QEMU self-test `kernel_verify.c` passes 54 assertions (x86_64 33, riscv64 21): x86_64 verifies `E_NOSYS`, six preserved registers bit-for-bit, monotonic time, context `exit(42)`/implicit `exit(0)`/no handle reuse/capacity; riscv64 verifies context switching and exit and **honestly notes the syscall entry awaits C-02** — an S-mode `ecall` is an SBI call intercepted by OpenSBI in M-mode and never reaches `stvec`; only a U-mode ecall crosses the trap. `check-single-core` now scans `kernel/` for concurrency primitives. The x86_64 release image grew 4,096 bytes (155,668→159,764, within budget); the self-test image budget rose by one 32 KiB page; the preserved-register probe moved to a dedicated assembly stub (no longer relying on the compiler to spill callee-saved registers around inline asm), and the self-test now runs before the benchmarks so a slow CI's 60 s window cannot truncate the C-01 output
- **R1 内核可靠性修复（K-01 / K-02 / K-03 / K-04 / L-02 / L-03）**：审计 C-02 时发现的隐患，逐条修掉并各自配可证伪回归。**K-01 中断状态**：系统调用退出与异常终止都从关中断的陷入路径到达，而 `kernel_ctx_switch_regs` 是 jmp、不碰 RFLAGS/sstatus —— 主循环会以关中断状态恢复运行，定时器从此静默，故障表现为「后面一切变慢」而不是报错。`kernel_ctx_exit()` 现在在切回引导前显式 `arch_int_set(1)`（新增 `arch_int_state`/`arch_int_set` 两架构钩子）。**K-02 陷入栈哨兵**：`traps.S` 保存原始 sp 后把 sscratch 置 0，使嵌套陷阱的内层帧落在外层帧下方而不是覆盖外层现场；RISC-V 陷入硬件会清 SIE，嵌套当前不可达，哨兵是让协议本身正确。**K-03 页表根初始化**：`kernel_ctx_init()` 里先调 `arch_kernel_paging_root()` 固定内核根，消除对「之前一定跑过一个内核上下文」这个偶然顺序的依赖。**K-04 入口寄存器清零**：两个 `user_enter_trampoline` 在 `iretq`/`sret` 前清零全部用户可见寄存器，否则用户程序一开机就能读到内核调用链残留的地址。**L-02 资源回收**：`arch_user_ctx_free()` 在退出路径归还用户槽位，三个用户上下文退出后可再创建（此前是累计 3 个后永久耗尽）。**L-03 复用清零**：`arch_user_ctx_setup()` 分配前清零代码页与栈页，新句柄不再读到上一个占用者的指令。回归测试新增 8 项：三条 `ticks keep advancing`（分别对应 sys_exit / 页故障 / W^X 故障）、三条 `the kernel address space is restored`、`no kernel register residue reaches user mode`、`a recycled user code page is zeroed before reuse`。**可证伪性实测**：把 `arch_int_set(1)` 注掉后，双架构各有 3 条 `FAIL ticks keep advancing`、`kernel failures = 3`，而 mmu/bench/brain/monitor 失败数保持 0 —— 证明断言真的在守护该不变量。双架构 `kernel failures = 0`（riscv64 246 项、x86_64 264 项断言）
  / **R1 kernel-reliability repairs (K-01/K-02/K-03/K-04/L-02/L-03)**: hazards found while auditing C-02, each fixed with its own falsifiable regression. **K-01 interrupt state**: both syscall exit and exception termination arrive via a trap path with interrupts already cleared, and `kernel_ctx_switch_regs` is a jmp that never touches RFLAGS/sstatus — the main loop would resume with interrupts off, silencing the timer so the failure presented as "everything got slower" rather than as an error. `kernel_ctx_exit()` now calls `arch_int_set(1)` before switching back to boot (new `arch_int_state`/`arch_int_set` hooks on both architectures). **K-02 trap-stack sentinel**: `traps.S` sets sscratch to 0 after saving the original sp, so a nested trap's inner frame lands below the outer frame instead of overwriting it; RISC-V trap entry clears SIE in hardware so nesting is currently unreachable — the sentinel makes the protocol itself correct. **K-03 page-table-root initialisation**: `kernel_ctx_init()` now calls `arch_kernel_paging_root()` first, removing the dependency on the incidental "some kernel context must have run before". **K-04 entry-register clearing**: both `user_enter_trampoline`s zero every user-visible register before `iretq`/`sret`, otherwise a user program could read the kernel call chain's residual addresses on its very first instruction. **L-02 reclamation**: `arch_user_ctx_free()` returns the user slot on the exit path, so a fourth context can be created after three have exited (previously a permanent 3-total cap). **L-03 zero-on-reuse**: `arch_user_ctx_setup()` zeroes the code and stack pages before reuse, so a new handle no longer reads the previous occupant's instructions. Eight new assertions: three `ticks keep advancing` (sys_exit / page fault / W^X fault), three `the kernel address space is restored`, `no kernel register residue reaches user mode`, and `a recycled user code page is zeroed before reuse`. **Falsifiability measured**: commenting out `arch_int_set(1)` produced three `FAIL ticks keep advancing` and `kernel failures = 3` on both architectures while mmu/bench/brain/monitor failures stayed at 0 — proving the assertions really guard the invariant. Both architectures report `kernel failures = 0` (riscv64 246, x86_64 264 assertions)
- **纯软件路线（三）：特权位跨系统调用核查（ABI 欠账清偿）**：syscall-abi §1 的"以上运行时行为待后续 QEMU 测试"欠账兑现。三枚探针（字节由汇编器实测）：**(1) x86 回读**——sys_time_read 往返后 pushfq 回读 RFLAGS，IOPL(12-13)/NT(14)/VM(17) 残留集合必须为零；**(2) riscv sstatus**——sys_time_read 往返后 U 态 `csrr sstatus` 必须非法指令受控终止（exit 130）——若内核经 sret 泄漏 SPP=1，恢复执行落在 S 态、此读成功，断言即失败；**(3) x86 popfq**——CPL3 popfq 置 IOPL=3 期望 #GP。探针 (3) 撤下并如实记录：**QEMU 对 CPL3 popfq 改 IOPL 是静默屏蔽而非 #GP**（本地复现 exit=0），该路径的硬件行为移至真机清单；探针 (1)(2) 双架构全绿（riscv64 341 / x86_64 359）。syscall-abi §1 的欠账行更新为已核实内容 + QEMU 屏蔽差异注记。边界说明：内核侧"不照抄用户提交的特权位"在 QEMU 下不可直接构造（用户根本无法置 IOPL），已核实的是往返后零残留这一可测半边。
  / **Pure-software route (3): privilege-bit verification across syscalls (ABI debt paid)**: the "runtime validation comes later" note in syscall-abi §1 is redeemed with three probes (bytes assembler-verified): **(1) x86 read-back** — after a sys_time_read round trip, pushfq reads RFLAGS back and the IOPL(12-13)/NT(14)/VM(17) residue set must be zero; **(2) riscv sstatus** — after the round trip, a U-mode `csrr sstatus` must be an illegal instruction that terminates the context (exit 130) - if the kernel leaked SPP=1 through sret, execution would resume in S-mode and the read would succeed, failing the assertion; **(3) x86 popfq** — a CPL3 popfq setting IOPL=3 was expected to raise #GP. Probe (3) was withdrawn and recorded honestly: **QEMU silently masks the CPL3 popf IOPL change instead of raising #GP** (reproduced locally, exit=0), so that path moves to the real-hardware checklist; probes (1) and (2) are green on both architectures (riscv64 341 / x86_64 359). The syscall-abi §1 debt line now carries the verified content plus the QEMU-masking divergence note. Boundary note: the kernel-side "never copy untrusted privilege bits" half is not directly constructible under QEMU (a user cannot even set IOPL); what is verified is the testable half - zero residue across the round trip.
- **纯软件路线（二·终）：宿主端 CANCEL 验收按纪律撤下（第三次 CI 失败）**：`1944d42` 的 QEMU 门禁第三次失败，签名 `cancel never latched (lost race 3x)`。三次失败三个签名（never latched → travel too short after retries → lost race 3x），同一根因的三个侧面：**icount 下 guest 远快于宿主，"先受理任务再取消"的两帧序列在宿主侧没有可靠窗口**——CANCEL 被处理时 away 任务已完成（done=1），cancel 幂等无效，cancelled 位永不为 1；重发、反向、结局有界等待都无法创造窗口，因为窗口在客体时间轴上而宿主只能看到自己的时钟。按入库纪律执行：**宿主端 CANCEL 阶段撤下**（brain_link.py 恢复五段验收，撤下处留注释说明原因与指向），**取消语义的确定性覆盖保留在内核自检**（真机前整改的 8 项回归：取消锁存、停止确认、busy 拒绝、取消后受理等），真实串口路径待硬件（届时物理串口 + 真实电机的时间常数与 icount 完全不同，可重新评估）。brain_link.py 本地三镜像回归全过（五段 OK）。客观记录：该断言本地 3/3 过、CI 0/3 过——icount guest 速度差异是决定性变量，这不是可以通过宿主侧重试修复的缺陷。
  / **Pure-software route (2, final): the host-side CANCEL acceptance withdrawn per discipline (third CI failure)**: the `1944d42` QEMU gate failed a third time with the signature `cancel never latched (lost race 3x)`. Three failures, three signatures (never latched → travel too short after retries → lost race 3x) - three faces of one root cause: **under icount the guest outruns the host by enough that the two-frame "accept a task, then cancel it" sequence has no reliable window on the host side** - by the time the CANCEL frame is processed, the away task has completed (done=1), the cancel is an idempotent no-op, and the cancelled bit never reads 1; resends, direction reversal and outcome-bounded waits cannot create a window, because the window lives on the guest timeline and the host only sees its own clock. Executed per the recorded discipline: the **host-side CANCEL phase is withdrawn** (brain_link.py back to the five-stage acceptance, with a comment at the removal site explaining why and pointing onward), and the **deterministic cancel coverage stays in the kernel selftest** (the 8 pre-bench regressions: cancel latch, stop confirmation, busy refusal, post-cancel acceptance). The real-UART path awaits hardware - physical serial with a real motor has completely different time constants from icount and can be re-evaluated then. brain_link.py re-verified locally on all three images (five-stage OK). Objective record: this assertion passed 3/3 locally and 0/3 on CI - the icount guest-speed difference is the decisive variable, not a defect fixable by host-side retries.
- **纯软件路线（二·修订二）：CANCEL 验收改为任务结局有界（修复第二次 CI 失败）**：`5141107` 的 CI 门禁再次失败——新签名 `away task completed before cancel (travel too short) after retries`（三次尝试全部输掉竞态）。两个设计缺陷浮出：**(a) 15 秒等待是宿主时钟**——icount 下 guest 比 host 快数倍，2 m away 任务（约 2 s guest）在宿主 15 秒内必然跑完，CANCEL 的 ACCEPT 回执是幂等回执（任务已完成时照样回 ACCEPT），读到它不能证明锁存；**(b) 重试用的 pos_m 过期**——away 完成后轴已在新位置，旧目标的新 away 任务秒完成，三连败。重写为**任务结局有界**的等待：不等宿主时钟，轮询 STATUS 直到出现任务结局——`cancelled=1 && stop_confirmed=1`（成功）或 `done=1`（输掉竞态）；期间每 5 次轮询**重发 CANCEL**（幂等：丢帧自愈，已锁存则无害）；away 帧丢失（request_id 未变）时重发 away+CANCEL；输掉竞态后以**最终 STATUS 的实时位置**反向 2 m 重新瞄准（消除过期 pos_m）。远程 away 帧与 CANCEL 帧都可能丢失——全部有重发兜底。验证：x86 selftest + 双架构发布镜像各 7 行 OK 全过。纪律：若此阶段第三次 CI 失败，将撤下宿主端取消阶段（保留内核自检覆盖）并把"宿主串口时序过强"记录为限制——不再让它阻塞主线。
  / **Pure-software route (2, revision 2): the CANCEL acceptance becomes task-outcome-bounded (fixes the second CI failure)**: the CI gate failed again on `5141107` — new signature `away task completed before cancel (travel too short) after retries` (all three attempts lost the race). Two design flaws surfaced: **(a) the 15-second wait was on the HOST clock** — under icount the guest outruns the host several-fold, so the 2 m away task (about 2 s guest) always completed within 15 host seconds, and the CANCEL's ACCEPT receipt is an idempotent receipt (sent even when the task was already done) — reading it proves nothing about the latch; **(b) the retry's pos_m was stale** — after the away task completed, the axis sat at the new target, so the re-aimed away task finished instantly, three losses in a row. Rewritten as a **task-outcome-bounded** wait: no host clock — poll STATUS until a task outcome appears, either `cancelled=1 && stop_confirmed=1` (success) or `done=1` (lost race); re-send CANCEL every 5 polls meanwhile (idempotent: self-heals a dropped frame, harmless once latched); a dropped away frame (request id unchanged) re-sends away+CANCEL; a lost race re-aims 2 m away in the reversed direction using the LIVE position from the final status (no stale pos_m). Both the remote away frame and the CANCEL frame can be lost — both carry resend fallbacks. Verified: x86 selftest plus both release images pass all seven OK lines. Discipline: if this phase fails CI a third time, the host-side cancel phase will be withdrawn (kernel selftest coverage retained) and "host serial timing too hostile" recorded as a limitation — it will not block the main line again.
- **纯软件路线（二·修订）：CANCEL/STATUS 宿主端验收健壮化（修复 CI 唯一失败）**：CI 完整门禁在 `180072b` 上失败——`check-brainlink-release` 的 x86_64 发布验收报 "cancel never latched"（本地三次全过）。注解甄别：bench 日志中的两处 "kernel-mode exception"（`arch_probe_write`/`arch_probe_exec`，本地日志同款、356 项断言照常全过）是 mmu_verify W^X 探针的**故意故障**，属注解 grep 的无差别误报；唯一真实失败是 CANCEL 阶段。根因：QEMU 的 16550 FIFO **无流控**——guest 在 WFI 等下一节拍时，宿主突发送达的帧字节会溢出被静默丢弃（快速 CI runner 的时序与本地不同；TASK(7) 的 38 字节帧在 ~25 次 CI 运行中侥幸未中招）。修复：CANCEL 阶段重写为**带重试的健壮流程**——每次尝试先读当前位置（STATUS 的 position_m），驱动 **2 m 反向** away 任务（消除与完成的竞态，且远离容差带），发 CANCEL，然后 STATUS 断言 `cancelled=1 && stop_confirmed=1 && done=0`；**丢帧（request_id 未变）或输掉竞态（away 任务先完成）都以新 request id 与反向目标重试**（至多 3 次，每次 travel ≥1 m）；随后的原目标新任务带一次重发兜底，断言 cancelled 位清零、带停止确认完成。验证：x86 selftest + 双架构发布镜像各 7 行 OK 全过。教训入库：串口帧的宿主端验收必须自带重试——QEMU 串口无背压，任何一次性帧都可能被静默丢弃。
  / **Pure-software route (2, revision): CANCEL/STATUS host acceptance hardened (fixes the one CI failure)**: the full CI gate failed on `180072b` — check-brainlink-release's x86_64 release acceptance reported "cancel never latched" (three local runs all passed). Annotation triage: the two "kernel-mode exception" blocks in bench-x86_64.log (`arch_probe_write`/`arch_probe_exec`; identical lines present in local logs with all 356 assertions passing) are the mmu_verify W^X probes' **deliberate faults** — a false positive of the annotation grep; the only real failure was the CANCEL phase. Root cause: QEMU's 16550 FIFO has **no flow control** — frame bytes sent in a burst while the guest sits in WFI overflow and are silently dropped (a fast CI runner's timing differs from local; the 38-byte TASK(7) frame had survived ~25 CI runs by luck). Fix: the CANCEL phase is rewritten as a **retry-hardened flow** — each attempt reads the current position (STATUS position_m), drives **2 m in the reverse direction** (eliminating the race with completion and staying far outside the tolerance band), sends CANCEL, then asserts STATUS `cancelled=1 && stop_confirmed=1 && done=0`; a dropped frame (request id unchanged) or a lost race (the away task completing first) retries with a fresh request id and a reversed direction (up to 3 attempts, each with >= 1 m of travel); the subsequent fresh task toward the original target carries one resend fallback and must complete with the cancelled bit cleared and a stop confirmation. Verified: x86 selftest plus both release images pass all seven OK lines. Lesson recorded: host-side acceptance of serial frames must carry its own retries — QEMU's serial has no backpressure, and any one-shot frame can be silently dropped.
- **纯软件路线（二）：CANCEL/STATUS 宿主端确定性验收**：`brain_link.py` 在既有五段验收之后新增确定性取消阶段——轴停在首个任务的目标上，故以 **0 mm 为目标的新任务必然处于运行态**，CANCEL 到达时不存在与完成的竞态；随后 STATUS 断言 `cancelled=1 && stop_confirmed=1 && done=0`（取消的任务绝不报告 done，且取消锁存伴随停止确认），再以原目标发新任务——立即受理、取消位清零、正常完成且带停止确认。busy 竞态（运行中发替换请求）因宿主-客体时序不可确定，仍由内核自检覆盖（BOARD 真机前整改的 8 项回归），文档注明分工。验收从五段扩为七段 OK；x86 selftest 与双架构发布镜像实测全过。遗留说明：真实串口路径仍待硬件（路线冻结中）。
  / **Pure-software route (2): deterministic CANCEL/STATUS host acceptance**: brain_link.py adds a deterministic cancel phase after the existing five-stage acceptance — the axis rests at the first task's target, so a new task toward **0 mm is guaranteed RUNNING** when the cancel arrives (no race with completion); STATUS must then report `cancelled=1 && stop_confirmed=1 && done=0` (a cancelled task never reports done, and the cancel latch comes with a stop confirmation), after which a fresh task toward the original target is accepted immediately, its cancelled bit reads 0, and it completes with a stop confirmation. The busy race (a replacement request while running) is not host-testable deterministically — it stays covered by the kernel selftest (the 8 pre-bench regressions), with the division documented. The acceptance grows from five to seven OK lines; verified on the x86 selftest image and both release images. Note: the real-UART path still awaits hardware (route frozen).
- **纯软件路线（一）：定时器抢占路径的寄存器级回归**：评审遗留的覆盖缺口——P2-3 的寄存器探针只覆盖 yield 路径（系统调用边界、RAX 已定义），定时器切出路径（ISR 内任意指令边界、完整现场保存/恢复）从未做过寄存器级验证。新探针：用户程序把 rcx..rbp（x86 14 个）/ a1..a6、a7、t1..t6、s1..s11、gp、tp、ra（riscv 27 个）装满魔数后**纯内存自增自旋 ≥400 万次**（约 3.2 个节拍，必然跨越 2 节拍的时间片切出点；自旋不碰任何魔数寄存器），跨抢占后逐寄存器回写栈页比对，再 exit(0)。测试不可空转：若切出/恢复丢失现场，要么魔数被破坏，要么 run_ticks 累计到 50 被看门狗以 124 击杀——两条路都让断言失败。字节码由汇编器实测（x86 nasm -f bin 295 字节——用内存自增自旋规避"唯一非魔数寄存器只有 rax"的自冲突；riscv clang 链接后提取 588 字节，自旋用不溢出的 a0 与非魔数的 s0）。新增 2 项断言（双架构全绿）：riscv64 340 / x86_64 358，全 failures = 0。路线决定记录：用户选择**纯软件路线**，硬件清单冻结（docs/hardware-bench.md 保留为后续硬件路线的输入）。
  / **Pure-software route (1): register-level regression for the timer-preemption path**: a coverage gap left from the review — the P2-3 register probe only covered the yield path (syscall boundary, RAX defined by the ABI); the timer slice-out path (arbitrary instruction boundary inside the ISR, full save/restore) had never been register-tested. New probe: the user program fills rcx..rbp (x86, 14 registers) / a1..a6, a7, t1..t6, s1..s11, gp, tp, ra (riscv, 27 registers) with magic values, then **memory-increment spins >= 4,000,000 times** (about 3.2 ticks, necessarily crossing the 2-tick slice boundary; the spin touches no magic register), writes every register back to the stack page across the preemption, and exits cleanly. The test cannot pass vacuously: if the slice/restore lost state, either a magic breaks or run_ticks accumulates to 50 and the watchdog kills with 124 — both fail the assertions. Bytecodes assembler-verified (x86 nasm -f bin, 295 bytes — a memory-increment spin sidesteps the self-conflict that the only non-magic register is RAX; riscv extracted from a clang-linked object, 588 bytes, spinning on the unspilled a0 and the non-magic s0). Two new assertions, both architectures green: riscv64 340 / x86_64 358, every failures line 0. Route decision recorded: the user chose the **pure-software route**; the hardware list is frozen (docs/hardware-bench.md kept as input for a future hardware route).
- **台架准备（四）：板卡事实表主体关闭（mainline DTS 为源）**：绕过宕机的 linux-sunxi，改用 mainline Linux 的 D1 设备树（GitHub API 拉取、base64 解码核对）完成 B1 主体核验。**升级为已核实**：DRAM 基址 0x40000000（`mbus dma-ranges = <0 0x40000000 0x80000000>`，2 GB 窗口）；**UART0 = 0x02500000 且寄存器几何为 reg-io-width=4、reg-shift=2**（DW_apb_uart，32 位访问、偏移<<2）——这条顺带抓出一个真实移植阻塞点：只改 UART 基址不够，8 位无移位的 console 访问在 D1 上读不到寄存器。据此新增 `BOARD_UART_IO_WIDTH/BOARD_UART_REG_SHIFT` 板卡参数并把 console.c 访问层按宽度参数化（qemu_virt=1/0，字节路径与改动前逐指令等价；d1=4/2）。其余核实：C906 `mmu-type="riscv,sv39"`、`rv64imafdc`（Sv39 约束升级为已核实）；Nezha 控制台 `serial0:115200n8`、uart0@PB8/PB9；I²C2=0x02502800（PB0/PB1，AS5600 候选落点）；PLIC=0x10000000（与 QEMU 的 UART 基址撞号——地址图确实完全不同）；timer=0x02050000。待核实收窄至三项：PWM 控制器基址（mainline 暂无节点）、fw_dynamic/BOOT0 衔接（需实际 BSP 构建）、PWM 引脚复用。回归：BOARD=qemu_virt 双架构自检与改动前一致（338/356，全 failures=0）；BOARD=d1 以新 UART 几何自检+发布两形态编译链接通过（仍不运行、不烧录）。
  / **Bench prep (4): the board fact sheet substantially closed (mainline DTS as source)**: with linux-sunxi down, B1 verification continued via the mainline Linux D1 device trees (fetched through the GitHub API, base64-decoded and checked). **Upgraded to verified**: DRAM base 0x40000000 (`mbus dma-ranges = <0 0x40000000 0x80000000>`, 2 GB window); **UART0 = 0x02500000 with register geometry reg-io-width=4, reg-shift=2** (DW_apb_uart, 32-bit access, offset<<2) — which surfaced a real porting blocker: changing the UART base alone is insufficient, an 8-bit unshifted console access reads nothing on the D1. Accordingly two new board parameters, `BOARD_UART_IO_WIDTH/BOARD_UART_REG_SHIFT`, and a width-parameterized console.c access layer (qemu_virt=1/0, byte path instruction-for-instruction equivalent to before; d1=4/2). Also verified: the C906 declares `mmu-type="riscv,sv39"` and `rv64imafdc` (the Sv39 constraint upgraded to verified); the Nezha console is `serial0:115200n8` with uart0 on PB8/PB9; I²C2=0x02502800 on PB0/PB1 (candidate AS5600 landing point); PLIC=0x10000000 (colliding with QEMU's UART base — the address maps really are different); timer=0x02050000. The unverified list narrows to three: the PWM controller base (no mainline node yet), the fw_dynamic/BOOT0 handover (needs the actual BSP build), and the PWM pin mux. Regression: BOARD=qemu_virt dual-arch self-tests identical to before (338/356, every failures line 0); BOARD=d1 compiles and links in selftest and release forms with the new UART geometry (still never run or flashed).
- **台架状态收口（文档，按纠偏评审执行）**：真机评审指出后半段从"按门槛执行"滑向"持续产出"——在电机类型与板卡路线未经确认的情况下，D1 资料与存根扩张过度。本次只收口文档、不改代码：统一启动链表述为 `BootROM → BOOT0 → mainline OpenSBI（generic）→ boot.S`（消除"T-Head D1 分支"与"mainline generic"的矛盾）；删除失去依据的总价区间（主控价格改为待实际报价，保留单项量级）；修正"task.c/brainlink.c 零修改"为准确表述（安全语义整改已定稿，后续移植只改板级层与设备层）；堵转场景从"手按电机轴"改为"固定治具 + 限流电源 + 受控负载"；C1 状态如实化为"默认 QEMU 回归通过；D1 仅编译链接证明，板级支持未完成"；D 工具状态如实化为"QEMU 路径回归通过；物理串口时序、复位与重连流程未验证"；`BOARD=d1` 全文标注为实验性存根、不计入台架完成度；台架方案开头新增整体完成度声明（QEMU 侧完成、真机侧未开始）。第 2 步（电机类型 + 路线选择）等待决策，未回答前不进入硬件路线。
  / **Bench status consolidation (docs-only, per the course-correction review)**: the hardware review found the later phase sliding from "execute by gates" into "keep producing" — D1 material and stubs expanded while the motor type and board route were still unconfirmed. This round only consolidates documentation, no code changes: the boot chain is unified as `BootROM → BOOT0 → mainline OpenSBI (generic) → boot.S` (removing the "T-Head D1 branch" vs "mainline generic" contradiction); unsupported total-price ranges are removed (board price becomes quote-pending, per-item magnitudes kept); "task.c/brainlink.c zero changes" is corrected to the accurate statement (the safety-semantics overhaul is finalized; later porting touches only the board and device layers); the stall scenario changes from "hold the shaft by hand" to "fixture + current-limited supply + controlled load"; C1's status is stated honestly as "default-QEMU regression green; D1 compile/link proof only, board support not finished"; the D tool's status as "QEMU path regression green; physical-serial timing, reset and reconnect unverified"; `BOARD=d1` is labeled experimental throughout and excluded from bench completion; the bench plan opens with an overall completion statement (QEMU side done, hardware side not started). Step 2 (motor type + route choice) awaits the decision; the hardware route does not proceed until then.
- **台架准备（三）：riscv64 板级参数化（C1）**：QEMU virt 的地址不再散落硬编码。新增 `BOARD ?= qemu_virt`（默认，全部数值与现值一致）与 `arch/riscv64/board/<name>/board.h`：DRAM 基址、内核装载地址、UART 基址、PCI ECAM 有无统一由板卡头文件给出。链接脚本改为模板 `linker.ld.in` 经预处理器生成（`$(BUILD)/linker.ld`，板卡头文件是唯一来源）；`kmain` 的 `pci_discover`、`mmu.c`/`user.c` 的 ECAM 大页以 `BOARD_HAS_PCI` 编译期剔除（D1 无 PCI——扫描不存在的 ECAM 只会读到全 1 并登记幽灵物件）。`BOARD=d1` 存根（数值为社区一致说法、按手册核实前只证明可编译、绝不用于烧录）以自检与发布两种形态编译+链接通过。回归：`BOARD=qemu_virt`（默认）下双架构自检与改动前逐项一致（riscv64 338 / x86_64 356，全 failures = 0，`.data initializer survived boot` 在列）。配置戳加入 BOARD——换板自动全量重编，不会复用旧对象。
  / **Bench prep (3): riscv64 board parameterization (C1)**: the QEMU-virt addresses are no longer scattered hard-coded values. A new `BOARD ?= qemu_virt` (default, every value identical to today's) plus `arch/riscv64/board/<name>/board.h` gives the DRAM base, kernel load address, UART base and PCI-ECAM presence from one board header. The linker script became a template `linker.ld.in` preprocessed into `$(BUILD)/linker.ld` (the board header is the single source); `kmain`'s `pci_discover` and the ECAM megapages in `mmu.c`/`user.c` are compiled out via `BOARD_HAS_PCI` (the D1 has no PCI — scanning a nonexistent ECAM reads all-ones and registers ghost objects). A `BOARD=d1` stub (values are the community-consensus ones; until verified against the manual it only proves compilability and is never flashed) compiles and links in both selftest and release forms. Regression: with `BOARD=qemu_virt` (default) both architectures' self-tests are item-for-item identical to before (riscv64 338 / x86_64 356, every failures line 0, `.data initializer survived boot` included). The config stamp now includes BOARD — switching boards triggers a full rebuild instead of reusing stale objects.
- **台架准备（二）：烧录流程与 OpenSBI 构建约定核实入库**：继续 B1 核验。新增两条已核实事实（均附来源）：**烧录流程**——官方 flash.html 证实 PhoenixCard + TF 卡「启动卡」模式，启动链日志可见 `BOOT0 is starting`（BootROM → BOOT0 → …）；**OpenSBI 构建约定**——mainline OpenSBI `docs/platform/thead-c9xx.md` 证实 D1 的 C906 经 **generic 平台**支持（`CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic make`，generic 平台为 FDT 驱动，无平台专属编译选项）。待核实清单相应收窄并标注现状：DRAM 基址（社区一致说法 0x40000000）与 UART 基址（社区一致说法 0x02500000 一带）仍按「社区一致、手册原文未直接取得（linux-sunxi.org 宕机、raw 源不可达）」如实降级；fw_dynamic 与 BOOT0 的衔接需按实际 BSP 构建核实。核验过程本身就是证据：所有「已核实」条目都带可回查的来源 URL，所有降级条目都写明了降级原因。
  / **Bench prep (2): flashing flow and OpenSBI build convention verified into the fact sheet**: B1 verification continues. Two more verified facts, both with sources: the **flashing flow** — the official flash.html confirms PhoenixCard + TF card in "boot card" mode, with the boot log showing `BOOT0 is starting` (BootROM → BOOT0 → …); the **OpenSBI build convention** — mainline OpenSBI `docs/platform/thead-c9xx.md` confirms the D1's C906 is supported via the **generic platform** (`CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic make`, FDT-driven, no platform-specific compile options). The unverified list narrows accordingly with statuses: the DRAM base (community consensus 0x40000000) and the UART base (community consensus around 0x02500000) stay honestly downgraded as "community-consistent, manual not directly obtained (linux-sunxi.org down, raw source unreachable)"; the fw_dynamic/BOOT0 handover still needs the actual BSP build. The verification process is itself evidence: every verified entry carries a checkable source URL, and every downgraded entry states why.
- **台架准备（一）：验收工具接入真实串口，选型错误按官方 Wiki 修正**：两件事。**（1）`brain_link.py` 增加真实 UART 传输层**：`--serial-port COM5`（或 `/dev/ttyUSB0`，配 `--baud`）跳过 QEMU、经物理串口与台架上的 DONos 通信——波特率经系统工具（Windows `mode`、POSIX `stty`）配置，读路径用后台线程 + 队列实现与 TCP 传输完全相同的超时轮询语义；全部协议断言（受理、断线自治、完成、去重、半包）对两种传输层一致。QEMU 路径重构后双架构回归通过（各五行 OK）。宿主时间只用于脚本自身的等待，不参与内核侧截止时间。**（2）台架选型按官方 Wiki 核实修正**：首版文档误写 "LicheePi Zero（D1s，16 MiB SiP）"——那是另一条产品线；官方「Lichee RV - Nezha CM」页（wiki.sipeed.com，2026-12-17 版）证实正确 SKU 是 **Lichee RV 核心模组**（全志 D1 / 玄铁 C906 @1 GHz、512 MB DDR3、TF 卡启动 + FEL 按键），已修正并新增「已核实事实（附来源）」与「待核实」两节：待核实清单明确 **D1 的 DRAM 基址 0x40000000 与 QEMU virt 的 0x80000000 不同**（`linker.ld`/`mmu.c`/`user.c` 里的写死值必须板级化）、OpenSBI D1 分支的构建与跳转约定、UART/PWM/I²C 引脚复用表——这些在采购前必须补齐，未核实不得宣称"已支持"。
  / **Bench prep (1): the acceptance driver gains a real-UART transport; board selection corrected per the official Wiki**: two things. **(1) `brain_link.py` gains a real-UART transport**: `--serial-port COM5` (or `/dev/ttyUSB0`, with `--baud`) skips QEMU and talks to DONos on the bench over the physical UART — the baud rate is configured through OS tooling (Windows `mode`, POSIX `stty`), and the read path uses a background thread plus a queue to give `lines()` the same timeout-polling semantics as the TCP transport; every protocol assertion (accept, disconnect autonomy, completion, dedup, partial frame) is identical for both transports. The refactored QEMU path re-passes on both architectures (five OK lines each). Host time only feeds the script's own waits, never kernel-side deadlines. **(2) Bench selection corrected per the official Wiki**: the first version wrongly named "LicheePi Zero (D1s, 16 MiB SiP)" — a different product line; the official "Lichee RV - Nezha CM" page (wiki.sipeed.com, version 2026-12-17) confirms the correct SKU is the **Lichee RV core module** (Allwinner D1 / XuanTie C906 @1 GHz, 512 MB DDR3, TF-card boot + FEL button); the document is corrected and now carries a "verified facts (with source)" section and an "unverified" section that explicitly lists **the D1 DRAM base 0x40000000 versus QEMU virt's 0x80000000** (the hard-coded values in `linker.ld`/`mmu.c`/`user.c` must become board parameters), the OpenSBI D1-branch build and jump convention, and the UART/PWM/I²C pin-mux tables — all must be closed before ordering, and nothing may claim "supported" while unverified.
- **真机前整改：停止是持续状态，轴在确认前不释放**：真机评审发现两处会让真实电机带电的语义缺口。**（1）零命令持续重发**：旧实现 `request_stop` 只发一次零，首次派发失败后仅计数 `rejected_cmds`，此后既不重试也不更新——本地故障已锁存，驱动器里却仍留着最后一条非零命令。现在停止请求发出后、确认之前，`update_stop` 每个控制周期都重发零命令；`stop_requested_at_ns` 保留首次时刻（其后才有资格确认停止）。**（2）取消/故障在确认前不释放轴**：旧 `active` 把已取消任务立即视为空闲，`CANCEL → 新 TASK` 可以在零命令未被驱动接受、编码器未采到零速时重新通电。现在任务从受理起持有轴，直到停止被确认（done、或取消/故障且停止已确认）才释放；`kernel_task_start` 与 brainlink 的 BUSY 拒绝同一语义双保险。设备离线导致的永久未确认会持续占用该轴（直到重启），是如实的安全姿态。**（3）故障中止立即派发零**：`abort_task` 锁存后同步调用 `update_stop`，不再等下一周期。回归新增 8 项（设备模型）：取消后确认前替换被拒、确认后释放并受理新任务、故障中止后同样拒绝替换、驱动器拒收时零命令每周期重试（`last_attempt==0`）且旧命令留在驱动器、未确认不报告 done、恢复后确认完成且 `rejected_cmds`/`stop_unconfirmed` 作为真实证据保留；另在堵转回归中补「确认前替换被拒」。协议文档（中英）同步改写忙碌/替换语义。
  / **Pre-bench fixes: stopping is a persistent state and the axis is held until confirmed**: the hardware review found two gaps that could leave a real motor energised. **(1) Persistent zero re-submission**: the old `request_stop` sent zero once; after a first refused dispatch it only counted `rejected_cmds` — the fault was latched while the driver kept the last non-zero command. Now `update_stop` re-sends the zero command every control period until the stop is confirmed; `stop_requested_at_ns` keeps the first-request time (only samples after it may confirm). **(2) Cancel/fault hold the axis until confirmed**: the old `active` treated a cancelled task as idle immediately, so `CANCEL → new TASK` could re-energise the axis before the driver accepted the zero or the encoder sampled zero speed. A task now holds the axis from acceptance until its stop is confirmed (done, or cancel/fault with the stop confirmed); `kernel_task_start` and the brainlink BUSY refusal enforce the same rule as a double guard. A permanently unconfirmed stop (device offline) keeps holding the axis until reboot — the honest safety posture. **(3) Abort dispatches zero immediately**: `abort_task` calls `update_stop` in the same instant instead of waiting a period. Eight new device-model regressions: replacement refused until a cancel confirms, axis released and a fresh task accepted after confirmation, the same refusal after a fault abort, zero retried every period under a refusing driver (`last_attempt==0`) with the old command left in the driver, no done while unconfirmed, recovery confirming completion with `rejected_cmds`/`stop_unconfirmed` preserved as evidence; plus a replacement-refusal assertion added to the stall regression. The protocol docs (zh/en) rewrite the busy/replacement semantics accordingly.
- **评审 P2（三）：寄存器级让出回归与协议忙碌/取消语义**：**（1）寄存器级让出回归**：用户程序把 rcx..rbp（x86 14 个）/ a1..a7、t1..t6、s1..s11、gp、tp、ra（riscv 27 个）全部装上魔数后 `sys_yield`，恢复后逐寄存器回写栈页比对——a0/RAX=0 是 yield 返回值，其余必须原样保留。字节码由汇编器实测生成（x86 nasm -f bin 276 字节；riscv clang 链接后提取 572 字节，含 gp/tp）。**（2）忙碌拒绝**：活动任务（已受理、未完成、未取消、无故障）存在时，新 `request_id` 的任务请求被拒（`BL_REJ_BUSY`）且活动任务原样保留——替换从「静默覆盖」改为显式语义：先 CANCEL 或等完成。**（3）显式取消**：`BL_REQ_CANCEL`（幂等，回 ACCEPT）→ `kernel_task_cancel()` 发出停止请求、置 `cancelled`；取消的任务绝不报告 done；取消后新任务可受理。STATUS 第 11 字节改为 `cancelled`。**（4）去重窗口语义成文**：`request_id` 会话内唯一、重启后归零（任务不跨重启存续）。回归新增 9 项（忙碌拒绝保留活动任务、取消置位并停止、取消后新任务受理、取消后任务正常完成、取消幂等、寄存器逐个保持）。
  / **Review-P2 (part 3): register-level yield regression and protocol busy/cancel semantics**: **(1) register-level yield regression**: the user program loads magic values into rcx..rbp (x86, 14 registers) / a1..a7, t1..t6, s1..s11, gp, tp, ra (riscv, 27 registers), yields, and after resumption writes every register back to the stack page for word-by-word comparison — a0/RAX=0 is the yield return value, everything else must survive byte-for-byte. Bytecodes were assembler-verified (x86 nasm -f bin 276 bytes; riscv extracted from a clang-linked object, 572 bytes, including gp/tp). **(2) Busy rejection**: while an active task exists (accepted, unfinished, uncancelled, fault-free) a task request with a new `request_id` is refused (`BL_REJ_BUSY`) and the active task stays intact — replacement changes from silent overwrite to explicit semantics: CANCEL first, or wait for completion. **(3) Explicit cancel**: `BL_REQ_CANCEL` (idempotent, ACKed) → `kernel_task_cancel()` issues the stop request and latches `cancelled`; a cancelled task never reports done; a fresh task is accepted after cancel. STATUS byte 11 becomes `cancelled`. **(4) Dedup-window semantics documented**: `request_id` is unique within a brain session and resets on DONos restart (no task survives a reboot). Nine new regressions (busy refusal preserves the active task, cancel latches and stops, post-cancel acceptance, post-cancel completion, idempotent cancel, per-register survival).
- **评审 P2（二）：可运行队列轮转调度与真实 sys_yield**：`kernel_ctx_rotate()` 从引导上下文按轮转次序挑一个 READY 且可抢占的用户上下文切入一个时间片；时间片由定时器抢占结束（或其让出/退出），控制权自然回到调用者——主循环两架构每轮调用，发布镜像即带此调度面（空队列时开销为一次表扫描）。`sys_yield` 从占位返回变为真实协作式让出：架构层在写回 a0/RAX=0 后不返回用户态，而是经 `kernel_ctx_yield()` 按完整现场保存并切回引导；恢复后从陷入返回点继续、得到返回值 0。只调度已标记可抢占的上下文——未标记的仍走显式 switch 与看门狗兜底。用户程序字节码由汇编器实测核对（x86 nasm -f bin 45 字节；riscv64 clang 链接后提取 48 字节——.o 里 jal 带重定位，直接抄 .o 会得到假回边）。回归新增 11 项（双架构全绿）：yield 往返后计数继续、第三次计数干净退出状态 0；双上下文轮转次序 A→B→A→B、各自完成、空队列拒绝轮转、两退出状态均为 0。ABI 文档补 sys_yield 真实语义（中英）。
  / **Review-P2 (part 2): runnable-queue rotation and a real sys_yield**: `kernel_ctx_rotate()` called from boot picks a READY preemptable user context round-robin and runs it for one slice; the slice ends by timer preemption (or yield/exit), returning control to the caller — both main loops call it every round, so the release image carries this scheduling face (an empty queue costs one table scan). `sys_yield` changes from a placeholder return to a real cooperative yield: the architecture layer writes a0/RAX=0 and, instead of returning to user mode, saves the complete machine state via `kernel_ctx_yield()` and switches back to boot; resumption continues at the trap-return point with return value 0. Only contexts marked preemptable are scheduled — unmarked ones keep the explicit-switch path with the watchdog backstop. User bytecodes were verified with assemblers (x86 nasm -f bin, 45 bytes; riscv64 extracted from a clang-LINKED object, 48 bytes — copying the .o directly yields a fake back-edge because jal carries a relocation). Eleven new assertions (green on both architectures): yield round-trips keep the counter growing, the third pass exits cleanly with status 0; two contexts rotate in order A→B→A→B, each finishing, an empty queue refuses rotation, both exit statuses are 0. The ABI docs (zh/en) now state the real sys_yield semantics.
- **评审 P2（一）：任务引擎与外部大脑链路拆入发布镜像**：此前 `kernel/task.c` 与 `kernel/brainlink.c` 列在 `SELFTEST_ONLY_C`，主循环接入也带 `DONOS_SELFTEST` 条件——QEMU 里验收过的自治能力并不在产品固件里，发布镜像跑了同样的启动流程却没有任何外部链路。现在两者作为产品机制无条件编入（自检探针与 kernel_verify 仍只进证据构建，check-slim 的符号门禁不变）；`make check-brainlink-release` 新增发布镜像行为门禁：两架构各自启动 `SELFTEST=0` 镜像跑完整外部大脑验收（受理、断开、自主完成、去重、半包恢复），并入 `check-all`。随拆分实测并修复验收工具自身缺陷：QEMU TCP 串口 `wait=off` 会在客户端接入前丢弃 guest 输出，发布镜像没有自检/基准阶段、启动极快，脚本永远等不到 live 横幅（两架构皆空日志）——改为 `wait=on`，QEMU 等首个客户端接入再启动 guest。发布 load 预算按机制拆分实测上调：x86 232K→240K（实测 241,684）、riscv 160K→168K（实测 163,856）；static 未超。双架构发布镜像验收五行 OK 全过。
  / **Review-P2 (part 1): task engine and brain link move into the release image**: `kernel/task.c` and `kernel/brainlink.c` were listed in `SELFTEST_ONLY_C` and the main-loop integration sat behind `DONOS_SELFTEST` — the autonomy validated under QEMU was not in the product firmware at all. Both are now unconditional product mechanisms (selftest probes and kernel_verify remain evidence-only; the check-slim symbol gate is unchanged); a new `make check-brainlink-release` release-behavior gate boots both `SELFTEST=0` images and runs the full external-brain acceptance (accept, disconnect, autonomous completion, dedup, partial-frame recovery), wired into `check-all`. While landing this, a defect in the acceptance tool itself surfaced and was fixed: with `wait=off`, QEMU's TCP chardev discards guest output until a client connects, and release images — with no selftest/bench phase — boot so fast that the script never saw the live banner (empty logs on both architectures); switched to `wait=on` so QEMU starts the guest only after the first client connects. Release load budgets raised on measured mechanism-split sizes: x86 232K→240K (measured 241,684), riscv 160K→168K (measured 163,856); static within budget. Release-image acceptance passes on both architectures with all five OK lines.
- **评审 P1 修复：任务语义与外部状态如实分离**：评审发现三处会让「完成」报告早于或异于物理事实的逻辑，逐条修复并配回归。**（1）任务受理事务化**：`kernel_task_start()` 先完成全部校验（参数、自述限位）再写入任务结构——旧实现先覆盖字段后查限位，一个被拒绝的越限目标会把正在执行的合法任务破坏掉；拒绝原因只记录在空闲结构上，活动任务原样保留。**（2）`done` 绑定停止确认**：`done = 到位保持（连续容差周期）且 stop_confirmed`；设备模式要求停止请求之后的新鲜零速采样，无设备模型以零命令被接受为确认——只数周期会在设备尚未确认停止时向外报告完成。`target_reached`（误差进入容差）作为独立状态保留。**（3）行程限位全程连续检查**：受理时捕获自述限位，实测位置越限即本地中止（外力、超调都可能越限，目标合法不代表安全）。**（4）命令派发结果回填**：`submit_cmd` 返回 `base_apply` 状态，拒绝计入 `rejected_cmds` 供诊断，不再默默丢弃。**（5）外部 STATUS 载荷 12→16 字节**：新增 `stop_requested`、`stop_confirmed`、`fault`、`target_reached`、`stop_unconfirmed` 字节，外部大脑不再只看一个 done 位；宿主验收新增「done 必须伴随 stop_confirmed」断言。回归新增 6 项（双架构全绿）：越限替换被拒且活动任务原样保留并继续完成、实测越限本地中止且停止可确认、中止任务绝不报告 done。riscv64 302 项、x86_64 320 项断言，kernel failures = 0；两架构外部宿主验收（含新断言）通过。自检 x86 load 预算 360K→364K（实测 368,660 字节）。
  / **Review-P1 fixes: task semantics keep reported state honest**: the review found three places where the "done" report could precede or diverge from physical fact; each is fixed with its own regression. **(1) Transactional task start**: `kernel_task_start()` validates everything (parameters, declared travel limits) before writing the task struct — the old code overwrote fields first and checked limits after, so a refused over-limit target destroyed the in-flight legal task; the refusal reason is recorded only on an idle struct, an active task is left byte-for-byte intact. **(2) `done` gated on stop confirmation**: `done = tolerance-held (consecutive in-band cycles) AND stop_confirmed`; device mode requires a fresh post-request zero-speed sample, the no-device model confirms when the zero command is accepted — counting cycles alone reported completion before the device confirmed rest. `target_reached` (error inside tolerance) is kept as an independent state. **(3) Continuous travel-limit enforcement**: limits captured at acceptance, measured position beyond them aborts locally (external force or overshoot can exceed travel even with a legal target). **(4) Dispatch results feed back**: `submit_cmd` returns the `base_apply` status; refusals count into `rejected_cmds` instead of being silently dropped. **(5) External STATUS payload 12→16 bytes**: adds `stop_requested`, `stop_confirmed`, `fault`, `target_reached`, `stop_unconfirmed` bytes so the external brain no longer relies on a single done bit; the host acceptance gains a "done requires stop_confirmed" assertion. Six new regressions (green on both architectures): an over-limit replacement is refused with the active task intact and still completing, a measured over-travel aborts locally with a confirmable stop, an aborted task never reports done. riscv64 302, x86_64 320 assertions, kernel failures = 0; host acceptance passes on both architectures including the new assertion. Selftest x86 load budget 360K→364K (measured 368,660 bytes).
- **R2 真抢占：可抢占用户上下文与专用中断栈**：`kernel_ctx_make_preemptable()` 把用户上下文标记为可抢占；时间片（`KERNEL_CTX_TIMESLICE_TICKS`=2 节拍）耗尽时，定时器在陷入里保存**完整用户现场**（x86 20 项 iretq 帧 + riscv 33 项陷入帧，存入 `kernel_context_t.preempt[]`）并切回引导；再次切入经专用恢复原语（x86 `arch_user_resume` 的 iretq / riscv 的 sret）从被中断的 PC 原样继续。未标记的上下文仍由看门狗兜底强制退出（退出码 124），两条终止路径互不干扰。**配套基建（缺一即挂，全部实测踩中）**：(1) x86 ISR 原本只保存易失寄存器 + r12——真抢占必须补齐 rbx/rbp/r13/r14/r15，否则恢复后非易失寄存器是恢复时刻的垃圾；(2) **专用中断栈**：x86 全向量 ist=1 + TSS.IST1，riscv sscratch 恒指陷入栈顶——陷入绝不再压在 boot 调用栈上，否则深陷入帧会踩坏 `boot_ctx.regs` 保存的可恢复续点帧（实测：第二次抢占跳回 boot 后续点被覆盖，无声挂死在 `kernel_ctx_exit` 的 boot 守卫 for(;;)，CPU 卡在 `jmp $`）；(3) **初始化顺序**：IST1/sscratch 必须在武装 IDT/stvec 之前就绪（x86 的 tss_init 原为惰性调用，riscv 复位值 sscratch=0 会让第一个陷阱 sp←0）；(4) **`arch_user_resume` 绝不能声明 noreturn**——它把调用返回点存为 boot 的可恢复续点，noreturn 会让编译器不生成续点代码，保存的返回地址实际指向链接器排布的下一个函数（kernel_ctx_exit 入口），第二次切回即无声挂死。回归新增 7 项（双架构全绿）：标记受理、切出后存活且 boot 恢复、恢复后寄存器继续（计数跨两次往返增长）、第三片继续、摘除标记后同一死循环被看门狗收尾、退出码仍为 124。riscv64 293 项、x86_64 311 项断言，全部失败计数为 0；自检 load 预算上调至 x86 360K / riscv 284K（static_ram 未变）。
  / **R2 true preemption: preemptable user contexts and a dedicated interrupt stack**: `kernel_ctx_make_preemptable()` marks a user context preemptable; when its slice (`KERNEL_CTX_TIMESLICE_TICKS`=2 ticks) expires, the timer saves the **complete user machine state** inside the trap (x86 20-entry iretq frame, riscv 33-entry trap frame, into `kernel_context_t.preempt[]`) and returns to boot; the next switch-in resumes from the interrupted PC via dedicated primitives (x86 `arch_user_resume` iretq, riscv sret). Unmarked contexts still fall to the watchdog backstop (exit 124); the two termination paths do not interfere. **Supporting infrastructure, every piece measured in failure first**: (1) the x86 ISR saved only caller-clobbered registers plus r12 — true preemption requires rbx/rbp/r13/r14/r15 too, otherwise restored non-volatiles hold garbage from the resume instant; (2) **a dedicated interrupt stack**: x86 all-vectors ist=1 + TSS.IST1, riscv sscratch permanently points at the trap stack — traps never push onto the boot call stack again, otherwise a deep trap frame clobbers the resumable kernel continuation saved in `boot_ctx.regs` (measured: after the second preemption the continuation returned over a trampled frame into `kernel_ctx_exit`'s boot guard for(;;), spinning silently at `jmp $`); (3) **initialisation order**: IST1/sscratch must be ready before the IDT/stvec is armed (x86 tss_init was lazy; riscv's reset sscratch=0 makes the first trap do sp←0); (4) **`arch_user_resume` must NOT be declared noreturn** — it stores the call's return point as boot's resumable continuation, and with noreturn the compiler emits no continuation code, so the stored return address actually points at the next function the linker placed there (kernel_ctx_exit's entry) — the second switch back to boot lands in it and silently hangs. Seven new assertions (green on both architectures): mark accepted, sliced-out context stays alive while boot resumed, resumed context keeps its live registers (a counter grows across two round trips), a third slice keeps counting, removing the mark hands the same loop to the watchdog, exit status still 124. riscv64 293 and x86_64 311 assertions, all failure counters zero; selftest load budgets raised to x86 360K / riscv 284K (static_ram unchanged).
- **R4 本地保护与外部大脑端到端验收**：`kernel/task.{c,h}` 增加可选整体超时、堵转超时、最大反馈年龄与目标限位检查；故障锁存后只发一次停止请求。`stop_requested`、`stop_confirmed`、`stop_unconfirmed` 分离：无设备的自积分模型按零命令语义确认；挂接设备时必须收到**停止请求之后**的新鲜零速采样才确认，陈旧/失效反馈明确留下未确认。双架构故障注入覆盖正常到位、堵转、反馈完全失效、整体超时与越限拒绝，新增 12 项断言。`kernel/brainlink` 接入两个主循环（每拍非阻塞收帧 + 推进任务），新增 100 ms 半包接收超时，只拒绝残帧、不动已受理任务。`tools/brain_link.py` 是 QEMU 外的独立宿主程序：经真实 TCP 串口后端提交任务、主动断开、重连查询、重发和半包断开。实测两架构均输出五行 OK：受理、断开、断开后完成、重发不重启、半包未受理。协议见 `docs/brain-link{,.en}.md`。诚实边界：这些是 QEMU 功能证据，不是实际电气断线、真实电机停止距离或硬件安全等级证明。
  / **R4 local protection and end-to-end external-brain acceptance**: `kernel/task.{c,h}` gains optional overall/stall timeouts, maximum feedback age and target-limit checks; a latched fault issues one stop request. `stop_requested`, `stop_confirmed` and `stop_unconfirmed` are distinct: the self-integrating no-device model confirms by its zero-command semantics, while a device requires a **fresh post-request** zero-speed sample; stale or failed feedback stays explicitly unconfirmed. Dual-architecture injection covers normal arrival, stall, total feedback loss, overall timeout and over-limit refusal with 12 new assertions. `kernel/brainlink` now runs in both main loops (non-blocking frame receive plus task step each tick) with a 100 ms partial-frame RX timeout that refuses only the fragment, never the accepted task. `tools/brain_link.py` is an independent host program outside QEMU: it submits through a real TCP serial backend, disconnects, reconnects to query, retries and splits a frame. Both architectures print five OK lines: accepted, disconnected, completed after disconnect, duplicate did not restart, partial frame never accepted. Protocol: `docs/brain-link{,.en}.md`. These are QEMU functional results, not electrical-unplug, physical stopping-distance or hardware-safety certification.
- **R3 位置任务引擎（执行服务自治，自检证据）**：`kernel/task.{c,h}` 实现最小位置任务——大脑一次性提交目标（target/容差/最大速率）后，执行层每个周期读实测位置、发一条收敛命令，进入容差带后停车并按周期保持，**全程不再需要任何脑部输入**。收敛律取 bang-bang（误差为正给 +max_rate，为负给 −max_rate；此前试过 err/2 比例律，指数衰减在 10 ms 周期下要十几秒才收敛，QEMU 800 周期跑不到位）。命令新鲜度窗口只有两个周期，执行层每周期续发——大脑消失后任务继续，陈旧命令只是失效，不会中断。证据：`kernel_verify.c` 新增 3 项断言（任务受理、自主到达容差内、完成时命令归零），双架构 1 ms 周期、2.0 m 行程、0.01 m 容差下 ~2000 周期收敛；测试结束时物件被摘除，不污染后续容量与长期运行基准。诚实边界：这是**执行服务自治**的最小可证载体（单轴、单活动任务、命令面仍是 base_apply），多任务队列、能力与端点 IPC 属于 C-04/IPC 阶段；本引擎是自检证据代码（SELFTEST_ONLY），不随发布固件出货。
  / **R3 position-task engine (executor autonomy, self-test evidence)**: `kernel/task.{c,h}` implements the minimal position task — the brain submits a target (target/tolerance/max rate) once; every cycle the executor reads the measured position, issues one converging command, and on entering the tolerance band stops and holds per cycle, **requiring no further brain input**. The convergence law is bang-bang (+max_rate for positive error, −max_rate for negative; an earlier err/2 proportional law decayed exponentially and failed to converge within 800 cycles at a 10 ms period). The command freshness window is only two cycles, renewed every cycle — after the brain vanishes the task continues, and a stale command merely expires without interrupting it. Evidence: three new assertions in `kernel_verify.c` (task accepted, autonomous arrival within tolerance, commanded motion zero on completion); on both architectures with a 1 ms period, 2.0 m travel and 0.01 m tolerance the task converges in ~2000 cycles; the object is unplugged at test end so the capacity and endurance benchmarks stay unpolluted. Honest scope: this is the **minimal provable carrier of executor autonomy** (single axis, single active task, command surface still base_apply) — multi-task queues, capabilities and endpoint IPC belong to C-04/IPC; the engine is self-test evidence code (SELFTEST_ONLY) and does not ship in the release firmware.
- **R3 外部大脑链路（帧协议）**：`kernel/brainlink.{c,h}` 实现 QEMU 串口上的外部大脑链路——帧格式 `[ver=1][type][seq][len][payload][sum16]`（小端，校验=帧头+载荷逐字节和低 16 位）；`BL_REQ_TASK`（request_id + target/tol/rate/period_ns，32 字节）、`BL_REQ_QUERY`（0 字节）；回执 `ACCEPT`/`REJECT`/`STATUS` 以十六进制转义行发出。**去重**：同一 `request_id` 重发只回执不重启任务——回执丢失后重发不会让电机重复执行；**半包防御**：只有头+载荷+校验齐备才动任务；超长帧/坏版本/坏校验/坏类型逐个拒绝并复位状态机；**断线即零字节**，已受理任务仍由执行层（kernel/task.c）驱动到底，与断线自主语义一致。双架构 QEMU 自检：合法任务帧受理→自主跑完；重复 request 不重启；新 request 可重启；坏校验帧不动任务；半包跨调用拼合成功；坏版本/超长帧被拒且链路复位。实现要点：`arch_trychar()` 非阻塞读（绝不阻塞执行服务）、超长帧即时拒绝且状态机复位、帧完成计数 1 次。修复过程中实测发现并修复两处缺陷（校验和未在新帧起始清零导致后续帧被误拒；帧完成时事件计数 +2 与拒绝路径计数 +1 不一致）。诚实边界：演示轴为内核自持的单根物件（C-04 能力/端点未落地前，大脑不选轴）；回执复用串口十六进制行格式而非独立通道；未做接线电平上的真正断线注入验收（QEMU 串口 RX 拔出无法注入），
  / **R3 external brain link (frame protocol)**: `kernel/brainlink.{c,h}` implements the external-brain link
  over the QEMU serial port — frame format `[ver=1][type][seq][len][payload][sum16]` (little-endian, checksum = low 16 bits of byte-wise sum over header+payload); `BL_REQ_TASK` (request_id + target/tol/rate/period_ns, 32 B) and `BL_REQ_QUERY` (0 B); receipts `ACCEPT`/`REJECT`/`STATUS` emitted as hex-escaped lines. **Dedup**: a re-sent `request_id` is acked but does not restart the task — a lost receipt followed by a retry never makes the motor run the leg twice; **partial-frame defence**: no task state changes unless header+payload+checksum are complete; oversize/bad-version/bad-checksum/bad-type are each refused with a state-machine reset; **disconnect is just zero bytes** and an already-accepted task keeps running under the executor (kernel/task.c), which is what disconnection-autonomy means. Dual-architecture QEMU self-test: a valid task frame accepted → autonomous completion; duplicate request does not restart; a fresh request does; a corrupted frame leaves the task untouched; a frame split across calls assembles correctly; bad-version/oversize frames refused and link resyncs. Two defects were found and fixed during bring-up (checksum not zeroed at a fresh frame start, mis-rejecting subsequent frames; frame-complete accounting counted +2 where the reject path counted +1). Honest scope: the demo axis is a single kernel-owned object (brain does not pick an axis until C-04 capabilities/endpoints land); receipts share the serial console as hex lines rather than a separate channel; no true wiring-level disconnect injection is possible under QEMU (serial RX cannot be removed),
- **R2 看门狗：失控用户上下文强制退出**：`kernel_ctx_user_tick()` 在每个定时器节拍由架构层回调；若当前跑的是用户上下文且已连续占用 `KERNEL_CTX_WATCHDOG_TICKS`（50 个节拍 ≈ 0.5 s）仍未让出，就以状态码 `KERNEL_CTX_EXIT_WATCHDOG`（124）强制退出该用户上下文——执行服务（引导上下文）回到主循环继续物件推进，不被大脑死循环饿死。两个架构的定时器路径都**先**重装下一次比较值 / 补发 EOI，再调用看门狗——否则看门狗强制退出时不返回，后续定时器永不触发，执行服务静默停摆。实测双架构均验证：注入死循环用户程序，被看门狗杀死（退出码 124），`ticks keep advancing` 断言通过。这是 R2 的第一步：它保证「用户死循环 → 执行服务不被饿死」，是 R4 故障验收的前提之一。注意：这替代不了真正的时间片轮转——本实现里用户上下文仍靠让出/退出让渡执行权，看门狗只是兜底强制收尾，不等于抢占式时间片调度。
  / **R2 watchdog: runaway user contexts are force-terminated**: `kernel_ctx_user_tick()` is invoked from each timer tick; if the current context is a user context that has monopolised the CPU for `KERNEL_CTX_WATCHDOG_TICKS` (50 ticks ≈ 0.5 s) without yielding, it is force-exited with status `KERNEL_CTX_EXIT_WATCHDOG` (124) — the executor (boot context) resumes the main loop and keeps advancing objects, so a brain's busy-loop cannot starve it. Both architectures **re-arm the next compare / acknowledge the PIC before** calling the watchdog — otherwise the watchdog's forced exit (which does not return through the normal ISR path) would leave the timer unasserted and the executor would silently stall. Verified on both architectures: a user program spinning in an infinite loop is terminated with status 124, and the "ticks keep advancing" assertion passes. This is the first R2 step: it guarantees "runaway brain ⇒ executor not starved", a prerequisite for R4 fault acceptance. Note it is not yet round-robin time-slicing — user contexts still relinquish the CPU by yielding or exiting; the watchdog is the hard backstop, not a preemptive scheduler.
- **R1 第二批修复（K-05 / K-06 / K-07 / L-06）**：**K-05 参数离线拒绝**：`kernel_user_addr_in_code/stack()` 取代原先宽松的「低半规范地址」检查 —— 后者会放进 0x0..0x3FFFFF 或 0x402000.. 的地址，而它们在任何用户页表里都不可映射，把一个本可离线拒绝的参数错误变成一次受控崩溃。注意栈上界是**闭区间**：用户栈向下增长，初始 SP 就等于 `KERNEL_USER_STACK_TOP` 本身，写成开区间会把合法初值一起拒掉（调试时实测踩中，双架构 12 项断言同时变红）。**K-06 切换临界区**：`kernel_ctx_switch`/`kernel_ctx_exit` 里 current、地址空间、陷入栈三样的换手窗口现在关中断 —— 定时器中断若在中间插入，ISR 会看到「current 已指向新上下文、而 CR3/satp 还是旧上下文」，于是用新上下文的栈跑在旧地址空间上。恢复的是被切换走那个上下文原有的中断状态，不是无条件开中断（基准测延迟时本来是关中断的，恢复后必须继续关着）。**K-07 故障归因**：异常现场现在记录 ctx 身份、故障类型、PC、地址四项；CPL0/S 态异常显式标记为 `kernel-mode exception (not a user fault)` —— 旧路径把内核自身缺陷和用户故障混在一起，于是「内核写坏自己」会被记成一次普通用户崩溃。**L-06 生命周期压力测试**：2000 轮「创建 → 运行 → 退出」全部成功，模拟大脑反复重启/替换的部署形态；每轮注入一段立即 `sys_exit(0)` 的用户程序（复用清零页会让第一条指令变成 0x00，#UD 每轮打印完整现场，既拖慢自检也不是「运行一轮」的语义）。回归新增 7 项：五项参数拒绝 + 拒绝不泄漏槽位 + 2000 轮压力。**可证伪性实测**：把栈上界改回开区间，双架构各有 12 项 FAIL。双架构 `kernel failures = 0`（riscv64 253 项、x86_64 271 项断言）
  / **R1 second batch (K-05/K-06/K-07/L-06)**: **K-05 offline parameter rejection**: `kernel_user_addr_in_code/stack()` replace the former loose "low canonical address" check — that check let through 0x0..0x3FFFFF or 0x402000.., which no user page table maps, turning an offline-refusable parameter error into a controlled crash. Note the stack upper bound is a **closed interval**: a user stack grows down, so the initial SP is exactly `KERNEL_USER_STACK_TOP`; an open interval refuses the legitimate initial value (measured during debugging: 12 assertions turned red on both architectures). **K-06 switch critical section**: the hand-off of current, address space and trap stack in `kernel_ctx_switch`/`kernel_ctx_exit` now runs with interrupts disabled — a timer interrupt landing mid-way would let the ISR see "current points at the new context while CR3/satp is still the old one", running the new context's stack on the old address space. The restore reinstates the switched-away context's original interrupt state, not an unconditional enable (the latency benchmark legitimately runs with interrupts off and must stay off). **K-07 fault attribution**: the exception scene now records context identity, fault type, PC and address; CPL0/S-mode exceptions are explicitly marked `kernel-mode exception (not a user fault)` — the old path conflated kernel defects with user faults, so "the kernel corrupted itself" was logged as an ordinary user crash. **L-06 lifecycle stress**: 2000 create/run/exit rounds all succeed, modelling a brain restarting or being replaced repeatedly; each round injects a user program that immediately `sys_exit(0)`s (reusing the zeroed page makes the first instruction 0x00, and the #UD scene printed each round both slows the self-test down and is not the semantics of "running a round"). Seven new assertions: five parameter rejections, rejection without leaking a slot, and the 2000-round stress. **Falsifiability measured**: reverting the stack bound to an open interval turned 12 assertions red on both architectures. Both architectures report `kernel failures = 0` (riscv64 253, x86_64 271 assertions)
- **用户态隔离（C-02）**：`kernel/context.c` 新增 `kernel_ctx_create_user()`——用户上下文拥有架构私有地址空间，`kernel_ctx_inspect()` 供陷入路径与自检读取内部状态。x86_64：`arch/x86_64/user.c` 构造**共享内核映射 + 私有用户叶表**：pml4/pdpt/pd 从内核表复制一次全槽共用，仅覆盖用户 VA 的 PD 项每槽私有（`arch_ctx_enter` 切换时改写该项并无条件重载 CR3——CR3 值相同不能跳过刷新），用户代码页 U+RX、栈页 U+RW+NX，内核页 U=0 对用户态不可见；GDT 增加 DPL=3 代码/数据段与 TSS 描述符（`ltr 0x28`），TSS.RSP0 指向该上下文的内核栈，CPL3→CPL0 陷入经 TSS 换栈；`user_enter_trampoline` 用 `iretq` 降级进入 CPL3。**关键教训一：64 位 TSS 的 RSP0 在偏移 4（一个 u32 保留字段之后），结构体必须 `packed`——按 u64 自然对齐时 RSP0 落到偏移 8，CPU 从偏移 4 读到 0，陷入时向非规范地址压栈触发 #SS→#DF→三重故障重启**（此前被误判为页表映射问题，`-d int` 异常日志一次定位）。IDT[0x80] 改为 DPL=3 中断门，用户态 `int 0x80` 直达 `syscall_dispatch`；`isr_dispatch` 检查保存的 CS 低 2 位，来自 CPL3 的任何 CPU 异常打印现场后 `kernel_ctx_exit(128+vector)` 受控终止——只杀该上下文，引导与其他上下文继续。riscv64：`arch/riscv64/user.c` 用 Sv39 构造共享 root（root[2]→内核 mid 表）+ 每槽私有用户 mid/叶表，用户叶表 code U+RX / stack U+RW，用户 mid 保留 MMIO 大页（无 PTE_U，U 态够不到；U 态异常的 S 态处理程序跑在用户页表上，打印现场需要 UART——删掉它们会让 trap 路径在 arch_puts 处 load-fault 死循环，这是实测教训二）；`traps.S` 重写为 sscratch 交换陷入栈：进入时 `csrrw sp, sscratch, sp` 区分 U/S 来源，原始 sp 存帧尾 offset 240，返回前 `arch_set_trap_stack()` 按当前上下文重设 sscratch；`arch_kernel_paging_root()` **必须缓存首次调用时的内核 satp**——直接返回当前 satp 会让退出用户上下文后的引导上下文永远切不回内核页表（教训三）；教训四（CI 定位）：`priv` 是 1 基槽位而池数组 0 基，x86_64 `arch_ctx_enter` 初版漏了 `-1`——u1 因此切进 u2 的页表、执行了 u2 的故障程序（CI 注解证据：#PF error=0x4、CR2=0x100000、RIP=0x400000，恰好是 u2 程序的第一条访存），本地旧 QEMU 曾因 .bss 布局侥幸通过；共享映射的切换索引与帧查询（arch_user_frame 同样 1 基）必须共用同一套基约定；`user_enter_trampoline` 清 `sstatus.SPP`、置 `SPIE` 后 `sret` 进 U 态；`trap_dispatch` 检查 `sstatus.SPP==0` 时对任何 U 态异常受控终止（128+scause）。双架构 QEMU 自检各 10 项新断言全绿（`kernel failures = 0`）：用户态系统调用返回 E_NOSYS(-9)、读内核 supervisor 页被页故障终止仅该上下文（x86_64 状态 142 / riscv64 141=scause13+128）、写自己的代码页被 W^X 页故障终止（riscv64 143=scause15+128）、故障后引导上下文继续运行、物件表步数不变；riscv64 用户程序用 `.option norvc` 定长编码，字节码由 clang 交叉汇编后逐字回填。自检镜像实测（budget gate 同步上调，页对齐留余量）：x86_64 load 331,796 / static 241,664；riscv64 load 252,064 / static 241,664。发布镜像同样编入机制与帧池：两个引导路径都把 .bss 并进**文件承载的 .data**（x86 PVH 加载器只映射 FileSiz>0 的段；rv 链接脚本合并输出段），因此帧池计入 load/static_ram 口径——发布实测 x86 load 225,300 / static 196,608、rv load 155,648 / static 192,512，release 预算相应上调（x86 load 232 KiB / static 208 KiB，rv load 160 KiB / static 208 KiB）；教训五：改共享数据结构前先核对两份链接脚本的 bss 落位，"数组是未初始化的"不等于"不占镜像"。FM-BRAIN-CRASH-01 与 FM-ADDRESS-SPACE-01 的 E1 证据落地；FM-IPC-POINTER-01（copy-in/out 校验）**在无指针型系统调用落地前暂不实现**，不计入本轮宣称。资源回收（FM-RESOURCE-LEAK-01）待 C-03/C-04 teardown
  / **User-mode isolation (C-02)**: `kernel/context.c` adds `kernel_ctx_create_user()` — a user context owns an architecture-private address space — and `kernel_ctx_inspect()` for trap paths and self-tests. x86_64: `arch/x86_64/user.c` builds a **shared kernel map + private user leaf tables**: pml4/pdpt/pd are copied from the kernel tables once and shared by all slots; only the PD entry covering user VA is per-slot (rewritten by `arch_ctx_enter` with an unconditional CR3 reload — the CR3 value is identical across user contexts, so a value-equality skip would be wrong), user code U+RX and stack U+RW+NX, kernel pages U=0 invisible to user mode; the GDT gains DPL=3 code/data descriptors and a TSS descriptor (`ltr 0x28`), TSS.RSP0 points at that context's kernel stack so CPL3→CPL0 traps switch stacks via the TSS; `user_enter_trampoline` drops to CPL3 via `iretq`. **Lesson one: the 64-bit TSS has RSP0 at offset 4 (after one u32 reserved field) and the struct must be `packed` — natural u64 alignment puts RSP0 at offset 8, the CPU reads 0 from offset 4, and the trap pushes its frame to a non-canonical address, producing #SS→#DF→triple-fault reboot** (previously misdiagnosed as a page-table mapping issue; one `-d int` exception trace located it). IDT[0x80] becomes a DPL=3 interrupt gate so user-mode `int 0x80` reaches `syscall_dispatch`; `isr_dispatch` checks the saved CS low bits and, for any CPU exception from CPL3, prints the scene and calls `kernel_ctx_exit(128+vector)` — killing only that context while boot and others continue. riscv64: `arch/riscv64/user.c` builds a shared root (root[2]→kernel mid table) plus per-slot private user mid/leaf tables, user leaves code U+RX / stack U+RW; the user mid keeps the MMIO megapages (no PTE_U — user mode cannot touch them, but the S-mode handler for a U-mode exception runs on the user page tables and needs the UART to print the scene; removing them makes the trap path loop forever on a load fault in arch_puts — measured lesson two); `traps.S` is rewritten around sscratch stack swapping: on entry `csrrw sp, sscratch, sp` distinguishes U vs S origin, the original sp is saved at frame offset 240, and `arch_set_trap_stack()` reprograms sscratch for the current context before return; `arch_kernel_paging_root()` **must cache the kernel satp from its first call** — returning the current satp means the boot context can never switch back to the kernel page tables after a user context exits (lesson three); `user_enter_trampoline` clears `sstatus.SPP`, sets `SPIE` and `sret`s into U mode; `trap_dispatch` terminates any U-mode exception (sstatus.SPP==0) with 128+scause. Both architectures' QEMU self-tests pass 10 new assertions each with `kernel failures = 0`: a user syscall returns E_NOSYS(-9), reading a kernel supervisor page is terminated by a page fault killing only that context (x86_64 status 142 / riscv64 141=scause13+128), writing its own code page is terminated by the W^X page fault (riscv64 143=scause15+128), boot keeps running after the fault, and object step counts are unchanged; riscv64 user programs use `.option norvc` fixed-length encodings back-filled byte-for-byte from clang cross-assembly. Self-test images measured (budget gate raised in step, page-aligned with headroom): x86_64 load 331,796 / static 241,664; riscv64 load 252,064 / static 241,664. The release image carries the mechanism and its frame pools too: both boot paths fold .bss into the file-backed .data (the x86 PVH loader only maps FileSiz>0 segments; the rv linker script merges the output sections), so the pools count toward load/static_ram — measured release x86 load 225,300 / static 196,608, rv load 155,648 / static 192,512, with release budgets raised accordingly (x86 load 232 KiB / static 208 KiB, rv load 160 KiB / static 208 KiB); lesson five: before reshaping shared data structures, check where both linker scripts place .bss — "the array is uninitialized" does not mean "it stays out of the image". FM-BRAIN-CRASH-01 and FM-ADDRESS-SPACE-01 gain E1 evidence; FM-IPC-POINTER-01 (copy-in/out validation) **stays unimplemented until a pointer-taking syscall lands** and is not claimed this round. Resource reclamation (FM-RESOURCE-LEAK-01) awaits C-03/C-04 teardown
- **微内核架构、系统调用 ABI 与故障契约（PR-01 修订）**：新增中英文 `kernel-architecture`、`syscall-abi`、`fault-matrix` 和 `kernel-baseline` 文档。修订后的 ABI 采用独立公共头文件 `include/donos/abi_v1.h`：运动事件 96 字节、物件快照 136 字节（含观测时刻、`SAMPLE_VALID`/`DEVICE_ATTACHED` 位，不再替大脑判定反馈新鲜度）、IPC 消息 144 字节（载荷 96 字节，可装下完整运动事件）；明确 8 字节对齐、小端、错误码、用户缓冲区规则、复制失败时保留队列消息、发送成功仅代表入队而非物件受理、有限相对等待与溢出语义、两架构寄存器保留表。`make check-abi` 双架构编译布局/端序探针、宿主结构校验与三个变异检查；`make check-kernel-boundary` 用编译器依赖解析覆盖直接/相对/传递 kernel 依赖、进程/IPC 类型和系统调用表面（六个变异全部变红）；`make kernel-size` 每次以固定配置 `SELFTEST=0 BRAIN=minimal DRIVERS=none` 重建镜像并记录产物 SHA-256 与提交/工具链报告（记录摘要用于把数字绑定到产物，不宣称逐字节可重现构建）。ABI 的用户指针隔离、权限与隔离属于运行时验收，须执行上下文、用户态隔离等阶段实现后在 QEMU 中证明，不在本提交宣称完成
  / **microkernel architecture, syscall ABI and fault contract (PR-01 revision)**: bilingual `kernel-architecture`, `syscall-abi`, `fault-matrix` and `kernel-baseline`. The revised ABI has a standalone public header `include/donos/abi_v1.h`: 96-byte motion event, 136-byte object snapshot (observed timestamp, `SAMPLE_VALID`/`DEVICE_ATTACHED` bits, freshness left to the brain), 144-byte IPC message carrying a full 96-byte payload; 8-byte alignment, little-endian, versioned errors, user-buffer rules, send-equals-enqueue-only semantics, finite relative waits without wrap, per-architecture preserved-register tables. `make check-abi` compiles layout/endianness probes on both targets, runs host structure validation and three mutants; `make check-kernel-boundary` resolves direct/relative/transitive kernel dependencies via compiler dependency output (six mutants); `make kernel-size` rebuilds both images under `SELFTEST=0 BRAIN=minimal DRIVERS=none` into a temporary directory and records commit/toolchain data plus each image's SHA-256 (the digest binds a number to an artifact; byte-identical reproducibility is not claimed). User-pointer isolation, authority and isolation are runtime acceptance requiring the execution-context and user-mode stages to land before QEMU proof, not claimed complete here
- **审查回归与变异验证**：`tests/host/test_audit.c` 固定以上四项行为（非法姿态被拒、`atan2` 边界、反向适配器边界、设备更换失效停止确认），并断言被拒换算不输出 wrapped 值；`tools/falsify-audit-fixes.sh`（`make check-audit-fixes`）逐个把实现改回缺陷形态，证明每项断言都能拒绝对应缺陷
  / **audit regression and falsification**: `tests/host/test_audit.c` pins the four behaviours (pose rejection, `atan2` boundary, inverted-adapter boundary, stop invalidation on device change) and asserts refused conversions emit no wrapped output; `tools/falsify-audit-fixes.sh` (`make check-audit-fixes`) restores each defect in turn and requires the matching assertion to fail
- **宿主长程浸泡与真实台架协议**：`tests/host/test_soak.c` 在单调时间轴上执行 200,000 次命令切换和 4,000 次热插拔，检查序号不回绕、成功采样时间不倒退、任务不跨命令继承、离开句柄不复活，并纳入 `make host-test`。新增中英文 `docs/hardware-bench.md`，给出日志字段、六类硬件场景、停止延迟和耐久性验收流程；这些是可执行协议，不是已完成的真机证据
  / **host-scale soak and real-bench protocol**: `tests/host/test_soak.c` performs 200,000 command switches and 4,000 hot-plug cycles on a monotonic timeline, checking sequence non-wrap, non-regressing sample success time, no timed-task inheritance across commands and no departed-handle resurrection; it is part of `make host-test`. Bilingual `docs/hardware-bench.md` documents log fields, six hardware scenarios, stopping-latency and endurance procedures; this is an executable protocol, not evidence of completed hardware acceptance
- **定时运动（D-01，物件侧已实现）**：`object_timed_start/status/cancel` 绑定当前已受理命令，首次驱动接受即起算截止时间；到期改写为零速度并分别记录「到期 / 零速已请求 / 驱动已接受 / 反馈确认停止」。期限溢出在任何非零下发前中断任务（新回执 `BLOCKED_TIMED`）；新命令、设备更换、断链和缺少写回调都会中断旧任务，绝不交给新命令或新设备。「反馈确认停止」要求驱动已接受零速、且独立反馈按大脑给定阈值持续新鲜保持；反馈中断重置保持计时。`make check-timed-motion` 用 `tools/falsify-timed-motion.sh` 的八种变异体证明回归能抓到每种违约；`tools/bench_log.py`（`make check-bench-log`）校验真实 JSONL 台架日志的时序、回执与停止确认结构，但只做结构校验——物理停止延迟仍需真实台架，软件门禁通过不表示真机可无人值守运行
  / **timed motion (D-01, implemented object-side)**: `object_timed_start/status/cancel` bind to the current accepted command; the deadline starts at the first driver-accepted dispatch. Expiry rewrites the command to zero and records "expired / zero requested / driver accepted / feedback-confirmed stop" separately. A deadline overflow interrupts the task before any non-zero dispatch (new receipt `BLOCKED_TIMED`); a new command, device replacement, broken chain or missing write callback interrupts the old task, never handing it to a new command or device. "Feedback-confirmed stop" requires driver-accepted zero plus independent feedback held fresh within a brain-chosen threshold and hold time; a feedback gap resets the hold. `make check-timed-motion` proves via eight mutants in `tools/falsify-timed-motion.sh` that the regression catches every violation, and `tools/bench_log.py` (`make check-bench-log`) validates ordering, receipts and stop-confirmation structure in a real JSONL bench log — structural validation only; physical stopping latency still requires a real bench, and passing software gates does not establish unattended operation on real hardware
- **设备命令回执与反馈新鲜度**：物件侧新增 `object_device_status()` 与 `object_feedback_fresh()`（见 `docs/device-feedback.md`）。驱动返回布尔值现在被记录为可审计的执行结果（`ACCEPTED/FAILED/BLOCKED_FRAME/NO_CALLBACK`），每条新命令重置回执、达到序号上限时拒绝新命令；`sample_at(ctx, now_ns, out)` 使成功采样带有时间，车轮与关节适配器按两次成功采样间隔估速，车轮位置改为挂接以来的累计位移。**驱动接受不等于物理运动**；大脑和监视器据此区分“驱动失败”“断链”和“实测过期”，监视器新增 `MON_E_DISPATCH` / `MON_E_FEEDBACK`，且不会用过期反馈参与偏差、越速判定或纠偏
  / **device receipts and feedback freshness**: `object_device_status()` / `object_feedback_fresh()` (see `docs/device-feedback.md`). Driver booleans are recorded as auditable dispatch results; a new command resets its receipt, and a sequence-limit object refuses new commands. `sample_at(ctx, now_ns, out)` timestamps successful samples; the wheel and joint adapters derive speed from the interval between successive successful samples, and wheel position accumulates since attach. **Driver acceptance is not physical motion**; brain and monitor can now distinguish driver failure, a broken chain and stale feedback. The monitor gained `MON_E_DISPATCH` / `MON_E_FEEDBACK` and only uses fresh feedback for drift/rate checks
- **`DRIVERS` 构建选项（`none` / `wheel` / `joint` / `wheel,joint`）**：默认发布镜像不再有任何设备适配器符号；显式启用后才会编进对应驱动。`make check-drivers` 断言默认镜像无适配器符号、`DRIVERS=wheel` 带入车轮适配器、切回 `none` 后符号消失；**头文件依赖**现在由编译器生成（`-MMD -MP`），修改头文件不再可能复用过期目标文件
  / **`DRIVERS` build option (`none` / `wheel` / `joint` / `wheel,joint`)**: the default release image carries no adapter symbols; they are linked only when requested. `make check-drivers` asserts the default image has none, `DRIVERS=wheel` brings in the wheel adapter, and switching back removes them. **Header dependencies** now come from the compiler (`-MMD -MP`), so editing a header can no longer leave stale objects linked
- **真实适配器的一致性套件** `tests/host/conformance_adapters.c`：对**实际发布的**车轮与关节适配器跑同一组 MO-1 条款（S-1/S-2/S-3/S-4/S-7/S-8 与 D-1），假硬件只提供计数器，换算代码必须由适配器自己完成；此前一致性只对为测试现写的假设备成立
  / **conformance suite for the real adapters** `tests/host/conformance_adapters.c`: the MO-1 clauses (S-1/S-2/S-3/S-4/S-7/S-8 and D-1) run against the **actually shipped** wheel and joint adapters. The fake hardware only supplies a counter; conversion is exercised through the real adapter code. Until now conformance only held for test-specific stub devices

### Changed / 变更 — **项目更名为 DONos**

- **项目名从 liteOS 改为 DONos**：改名覆盖三种形态 —— 正文 `liteOS` → `DONos`、宏与头文件保护 `LITEOS_*` → `DONOS_*`（含 `DONOS_SELFTEST`）、镜像名 `liteos.bin` → `donos.bin`。涉及 42 个文件：源码、链接脚本、Makefile、`tools/*.sh`、`.github/workflows/*.yml`、`CITATION.cff`、`LICENSE` 首行与全部中英文文档。全库已核对无旧名残留。**注意**：`DONos` 与华为的 `LiteOS` 无关，改名同时消除了这一名称撞车
  / **the project is renamed from liteOS to DONos**: the rename covers three forms — prose `liteOS` → `DONos`, macros and header guards `LITEOS_*` → `DONOS_*` (including `DONOS_SELFTEST`), and the image name `liteos.bin` → `donos.bin`. It touches 42 files: sources, linker scripts, the Makefile, `tools/*.sh`, `.github/workflows/*.yml`, `CITATION.cff`, the first line of `LICENSE` and every bilingual document. The tree was checked for leftovers and none remain. **Note**: `DONos` is unrelated to Huawei's `LiteOS`; the rename also removes that name collision

### Changed / 变更 — **许可证：MIT → GPL-2.0-only**

- **项目许可证改为 GPL-2.0-only，并给每个源文件加上机器可读的 SPDX 标识**：`LICENSE` 现在是 GNU GPL v2 全文；全部 64 个源文件（`.c`/`.h`/`.asm`/`.S`/`.ld`/`.sh`/`Makefile`）首行都带 `SPDX-License-Identifier: GPL-2.0-only`，`.sh` 保留 shebang 在首行。`README` 徽章与 `CITATION.cff` 的 `license` 字段同步。**这是实质性变更**：GPL-2.0-only 是强著性许可，分发衍生作品必须以同一许可提供完整源码，不能再改为闭源。新增门禁 `make check-spdx` 逐文件断言标识存在、且与 `LICENSE` 一致 —— 只写在 README 里的一句话挡不住「某个文件被单独拿走时没有任何许可证信息」这个真实风险
  / **the project licence changes from MIT to GPL-2.0-only, with a machine-readable SPDX tag in every source file**: `LICENSE` now carries the full GNU GPL v2 text, and all 64 source files (`.c`/`.h`/`.asm`/`.S`/`.ld`/`.sh`/`Makefile`) start with `SPDX-License-Identifier: GPL-2.0-only` (scripts keep the shebang on line 1). The README badge and the `CITATION.cff` licence field were updated too. **This is a substantive change**: GPL-2.0-only is a copyleft licence, so derived works must ship complete source under the same licence and can no longer be closed. The new `make check-spdx` gate asserts the tag per file and that it agrees with `LICENSE` — a sentence in the README cannot prevent the real risk of a single file being taken away with no licence information at all

### Changed / 变更 — **破坏性：事件结构与 `motion[]` 语义**

- **`motion[]` 的量纲冻结**（设计决定 18）：此前 `motion` 的含义随物件而定，
  `object.c` 按「每个控制周期的位移」解释，文档多处按「速度」解释，两者
  只在周期恰为 1 秒时一致。现冻结为 `motion[0..2]` = 线速度（m/s）、
  `motion[3..5]` = 角速度（rad/s），全部 Q32.32；物件按自述 `period_ns`
  积分：`position += v * period_ns`。设备原生单位由物件适配层换算。
  **旧代码里 `motion = 3` 会导致物件每周期走 3 米，迁移时必须乘上 `1 << 32`**
  / **`motion[]` units are frozen** (decision 18): the meaning of `motion` used
  to be per-object; `object.c` read it as "displacement per control period"
  while several docs read it as "velocity", and the two agreed only when the
  period happened to be one second. It is now linear velocity in m/s
  (`motion[0..2]`) and angular velocity in rad/s (`motion[3..5]`), Q32.32, and
  an object integrates over its declared `period_ns`
- **`duration_ns` 改为命令新鲜度窗口**（设计决定 10 修订）：此前它只是
  「事件有效时长」的说明性字段，**从未被任何代码读取** —— `MOTION_E_DEADLINE`
  是一个永远不可能返回的状态码。现在事件自带 `issued_at_ns`，只在
  `[issued_at_ns, issued_at_ns + duration_ns]` 内可被接受，过期命令以
  `MOTION_E_DEADLINE` 拒绝且绝不执行；拾取器模型的「接受后自持」不变。
  零长度窗口、端点回绕、未来事件一律 `MOTION_E_INVAL`
  / **`duration_ns` becomes a command freshness window** (decision 10, revised):
  it used to be documentation only — **no code read it**, so `MOTION_E_DEADLINE`
  was a status code that could never be returned. An event now carries
  `issued_at_ns` and is acceptable only within
  `[issued_at_ns, issued_at_ns + duration_ns]`; a late command is refused with
  `MOTION_E_DEADLINE` and never executed, while pick-and-place
  self-sustaining motion after acceptance is unchanged. Zero-length windows,
  wrapping endpoints and events from the future are all `MOTION_E_INVAL`
- **`motion_event_t` 增加 `issued_at_ns` 字段**：结构体成员增至 6 个
  / **`motion_event_t` gains `issued_at_ns`**: six members instead of five
- **一个接口签名变更**：`void object_set_state(...)` → `bool object_set_state(...)`。
  姿态在入口校验，非法姿态整份拒绝，调用者必须能知道
  / **one signature change**: `void object_set_state(...)` becomes
  `bool object_set_state(...)`. The pose is validated on entry and an invalid
  pose is refused as a whole, so the caller has to be able to learn that
- **一个解算接口的返回类型变更**：`bool object_resolve(...)` →
  `object_resolve_status_t object_resolve(...)`。断链、成环、链过深、算术溢出
  从此可以区分；注意 `OBJECT_RESOLVE_OK` 为 0，因此**不能**再把返回值直接
  当真值使用
  / **one return-type change**: `bool object_resolve(...)` becomes
  `object_resolve_status_t object_resolve(...)`. A broken frame, a cycle, an
  over-long chain and arithmetic overflow are now distinguishable; note that
  `OBJECT_RESOLVE_OK` is 0, so the result must **not** be used as a boolean
- **一个查询接口重命名**：`object_is_still(wire)` →
  `object_commanded_is_zero(wire)`。旧名字错误暗示它判断世界中的实际静止；
  实际上它只读取相对 `frame` 的当前命令。参照系本身运动时，命令为零的物件
  在世界中仍然运动
  / **one query API rename**: `object_is_still(wire)` becomes
  `object_commanded_is_zero(wire)`. The old name incorrectly implied measured
  stillness in the world; the query only reads the current command relative to
  `frame`. An object with a zero command still moves in the world when its frame
  moves
- **一个接口签名变更**：`void object_describe(...)` →
  `bool object_describe(...)`。申报可能被校验拒绝，调用者必须能知道 ——
  静默拒绝正是死字段的来源
  / **one signature change**: `void object_describe(...)` becomes
  `bool object_describe(...)`. A description can now be refused by validation
  and the caller has to be able to learn that — a silent refusal is exactly how
  dead fields are born
- **两个接口签名变更**：`base_apply(const motion_event_t *)` →
  `base_apply(u64 now_ns, const motion_event_t *)`；
  `u32 object_run(u64 now_ns)` → `object_run_status_t object_run(u64 now_ns, u32 *stepped)`。
  调用者必须提供提交时刻，并检查执行层是否接受了这个时刻；新增只读
  `u64 object_now_ns(void)` 供调用者在同一条时间轴上取「现在」
  / **two signature changes**: `base_apply(const motion_event_t *)` becomes
  `base_apply(u64 now_ns, const motion_event_t *)`, and
  `u32 object_run(u64 now_ns)` becomes
  `object_run_status_t object_run(u64 now_ns, u32 *stepped)`. Callers must
  supply the submission instant and check whether the execution layer accepted
  it; a read-only `u64 object_now_ns(void)` lets a caller read "now" on that
  same timeline

### Fixed / 修复

- **设备执行失败与旧反馈不可区分**：物件新增 `object_device_status()`，报告命令序号、下发结果与成功采样时间；`object_feedback_fresh()` 按调用者指定年龄检查反馈。驱动成功仅表示接受，不表示物理运动完成。新命令清除旧回执，挂接/摘除清除采样有效性；失败采样保留历史值和成功时间。基座不新增状态
  / **device failures and stale feedback were indistinguishable**: object-side status exposes command sequence, dispatch result and successful sample time; freshness uses a caller-selected maximum age. Driver acceptance is not physical completion. New commands reset receipts, device changes invalidate feedback, and failed samples preserve historical values and success time. The base gains no state
- **Linux 全量门禁的 x86_64 自检页故障与串口解析失败**：链接脚本显式收集 medium 模型的大数据输入段，确保它们进入既有页表映射；修改链接脚本会触发重链。基准脚本将串口日志的 CRLF 规范化为 LF，使 Linux 与 Windows 使用相同的整行断言
  / **Linux full-gate x86_64 page fault and serial parsing failure**: the linker script collects medium-model large data sections into the existing page mappings, and editing the script triggers a relink. The benchmark script normalizes serial logs from CRLF to LF so Linux and Windows use the same whole-line assertions
- **带参照系的控制器安装失败会卸掉旧控制器**：`control_install_framed()` 现在先在局部候选中初始化并校验，全部成功后才提交控制器和安装计数；失败保留原配置、节拍与统计。`control_set_frame()` 接受 `FRAME_WORLD`，并在参照接线无效时保留原参照系；普通安装复用同一路径。宿主回归覆盖运行中失败替换、旧句柄失效、世界系和成功替换后的首次排期，`tools/falsify-p1-handover.sh` 分别注入三种故障，断言测试确实变红。卸载说明也已修正：撤去命令来源不改变物件已接受的命令
  / **a failed framed controller install removed the running controller**: `control_install_framed()` now initializes and validates a local candidate, committing the controller and install count only after every check succeeds; failure preserves configuration, scheduling and statistics. `control_set_frame()` accepts `FRAME_WORLD` and keeps the previous frame when a reference wire is invalid; ordinary installs use the same path. Host regressions cover failed replacement while running, stale handles, the world frame and first-cycle scheduling after a successful replacement. `tools/falsify-p1-handover.sh` injects three faults separately and requires each to turn the test red. The uninstall documentation also now states that removing a command source does not change commands already accepted by an object
- **Linux CI 无法执行工具脚本**：`tools/*.sh` 在 Git 中均被记录为 `100644`，MSYS2 上可运行却在 Linux 检出后触发 `Permission denied`（退出码 126）。现在把脚本的 Git 模式改为 `100755`，并保留基准调用的标准错误，使后续失败原因可见；不以 CI 临时 `chmod` 掩盖仓库权限错误
  / **Linux CI could not execute the tool scripts**: `tools/*.sh` were tracked as `100644`; MSYS2 ran them, but a Linux checkout failed with `Permission denied` (exit 126). The scripts are now tracked as `100755`, and the benchmark invocation preserves stderr so failures remain visible; CI does not hide the repository defect with a temporary `chmod`
- **宿主门禁从零构建时链接失败（发布阻断）**：一致性套件 `conformance_mo.c` 已经 `#include` 了 `drivers/motion/mo_standard.c`，构建规则又把同一文件作为独立源文件传进链接，于是 `mo_clause_name` 重复定义。增量构建会因目标文件已存在而跳过这条规则，只有 `rm -rf build` 或 `make -B` 之后才暴露 —— 这也是「门禁全绿」需要被收回的原因之一。现在规则只编译测试本身，宿主测试与 UBSan 在干净构建下都能跑到
  / **the host gate failed to link from a clean build (release blocker)**: the conformance suite `conformance_mo.c` already `#include`s `drivers/motion/mo_standard.c`, and the build rule passed that same file to the linker as a separate source, so `mo_clause_name` was defined twice. An incremental build skipped the rule because the object already existed; only `rm -rf build` or `make -B` exposed it — which is why the earlier "all gates green" had to be withdrawn. The rule now compiles the test alone, and host tests plus UBSan run from a clean build
- **切换 `BRAIN` 后镜像沿用旧配置的对象**：`ARCH`、`SELFTEST`、`BRAIN` 决定哪些源文件参与编译，却不改变输出目录；旧构件比新源文件新，切回 `BRAIN=minimal` 之后链接出的镜像仍带 `leg_ik`、`gait_step`、`quad_step` 等机器人层符号 —— 门禁测到的配置与实际镜像不是同一件事。构建系统现在用配置戳（`build/<arch>[/selftest]/.build-config`）把当前配置记进依赖：配置变化则全部目标文件失效并重编，配置不变则戳不被重写、不触发无谓的全量重编。`make check-brain-variants` 也改为在**同一个输出目录**里跑 `minimal → robot → minimal`，并逐次断言符号集；`tools/falsify-p0-config.sh` 生成去掉配置戳的变异体，复现「切回 minimal 仍带 5 个 robot 符号」，证明这条门禁不是永远为真
  / **a `BRAIN` switch reused objects from the previous configuration**: `ARCH`, `SELFTEST` and `BRAIN` change which sources are compiled without changing the output directory; stale objects were newer than the new sources, so after switching back to `BRAIN=minimal` the linked image still carried `leg_ik`, `gait_step`, `quad_step` and friends — the gate and the actual image were not talking about the same configuration. The build now records the current configuration in a stamp (`build/<arch>[/selftest]/.build-config`) that every object depends on: a configuration change invalidates all objects and forces a rebuild, while an unchanged configuration does not rewrite the stamp and therefore does not trigger a pointless full rebuild. `make check-brain-variants` now runs `minimal -> robot -> minimal` in the **same output directory**, asserting the symbol set after each step, and `tools/falsify-p0-config.sh` builds a stamp-free mutant that reproduces "switched back to minimal, still 5 robot symbols", proving the gate is not vacuously true
- **配置戳规则抢走了默认目标，裸 `make` 什么都不编译**：把配置戳做成规则之后，它成了文件里**第一条**规则，于是 GNU make 的默认目标从 `all` 变成那个戳文件；裸 `make` 只生成戳、不编译任何东西，而门禁里的 `$(MAKE) ARCH=… >/dev/null` 把失败彻底吞掉，表现为「几秒内 exit 2」这种无法定位的错误。现在显式声明 `.DEFAULT_GOAL := all`，默认目标不再取决于规则书写顺序。同一处还把配置戳从解析期 `$(shell)` 改为具名规则：`$(shell)` 在别的宿主上失败时戳文件不会存在，而所有目标文件都依赖它，make 会立刻以「没有规则可制作目标」退出
  / **the configuration-stamp rule hijacked the default goal, so a bare `make` compiled nothing**: once the stamp became a rule it was the **first** rule in the file, so GNU make's default goal moved from `all` to that stamp file; a bare `make` only produced the stamp and compiled nothing, while the gate's `$(MAKE) ARCH=... >/dev/null` swallowed the failure entirely, presenting as "exit 2 after a few seconds", which is impossible to localise. `.DEFAULT_GOAL := all` now makes the default goal independent of rule ordering. The same change turns the stamp from a parse-time `$(shell)` into a named rule: if `$(shell)` fails on another host the stamp file never exists, and because every object depends on it make exits immediately with "no rule to make target"
- **CI 与本地跑的不是同一件事**：验证工作流曾按架构拆成矩阵，每步只跑基准的一部分，跨架构门禁（体积预算、变体符号、文档成对、SPDX、基座纯净性）从未在 CI 上执行 —— 于是 CI 绿灯不代表本地门禁通过。现在 CI 用一个 `full-gate` 任务直接跑 `make check-all`，并在失败时上传基准与体积日志；CI 与本地没有第二套定义
  / **CI and local ran different things**: the verification workflow was split into a per-architecture matrix where each step ran only part of the benchmark, so the cross-architecture gates (size budgets, variant symbols, document pairing, SPDX, base purity) never executed in CI — a green CI did not mean the local gate passed. CI now runs `make check-all` in a single `full-gate` job and uploads the benchmark and size logs on failure, so there is exactly one definition of the gate
- **世代号回绕让旧句柄复活**：接线表每个槽位的世代号到达 `0xFFFFFFFF` 后，上一次实现的「回绕成 0 就改回 1」会造出与**第一次使用**完全相同的句柄，旧大脑缓存的接线从此指向一个陌生物件；1 kHz 热插拔下约 50 天就会发生。现在世代号耗尽的槽位**永久退役**，分配器不再从它发号，句柄绝不复用
  / **generation wraparound resurrected old handles**: once a wiring-table slot's generation reached `0xFFFFFFFF`, the old "wrap to 0, force back to 1" logic minted a handle identical to the **first-ever** use, so a brain caching that wire suddenly addressed a stranger; at 1 kHz hot-plug this takes about 50 days. A slot whose generation is exhausted now **retires permanently**, the allocator issues no further handles from it, and a handle is never reused
- **热插拔时命令可能进了错误的参照系**：`object_plug()` 先把接线发布出去再初始化其余字段，而 `find_by_wire()` 只认接线字段 —— 窗口里命令会被接受，却按**上一个占用者**的 frame、周期与速率上限判定。现在接线是最后一个被写入的字段，可见即就绪；`object_unplug()` 也先置不可见再交还接线
  / **a command could enter the wrong frame during hot-plug**: `object_plug()` published the wire before initialising the rest, and `find_by_wire()` matches on the wire fields alone — a command accepted in that window was judged by the **previous occupant's** frame, period and rate limit. The wire is now the last field written, visible-means-ready; `object_unplug()` likewise makes the object invisible before returning the wire
- **非单位四元数被当作旋转使用**：`object_set_state()` 接受任意姿态，
  `rotate3()` 只把**全零**四元数当作「无旋转」。于是 (2,0,0,0) 或 (1,1,0,0)
  这样的输入会被当成合法旋转，把向量缩放两倍或 √2 倍 —— 错误表现成精度问题。
  现在姿态在入口按 `|q|² = 1 ± 1/1024` 校验，非法姿态**整份拒绝**、一个字段
  都不写入；全零仍表示「未申报姿态」，按无旋转处理，因为「还没上报」不是
  「报了错的」
  / **non-unit quaternions were used as rotations**: `object_set_state()`
  accepted any orientation and `rotate3()` treated only the **all-zero**
  quaternion as "no rotation". An input like (2,0,0,0) or (1,1,0,0) was taken
  as a valid rotation and scaled vectors by 2 or by sqrt(2) — an error that
  disguises itself as precision loss. A pose is now validated on entry against
  `|q|^2 = 1 +/- 1/1024` and an invalid one is **refused as a whole**, writing no
  field at all; all-zero still means "no pose declared" and maps to no rotation,
  because "not reported yet" is not "reported something wrong"
- **成环与「链过深」共用同一个失败**：`object_resolve()` 只用
  `depth >= OBJECT_FRAME_DEPTH_MAX` 一个判定，于是一条合法但较长的链会被
  报成环，而真实成环与「需要缩短链」两种现场无法区分。现在记下走过的接线，
  重复出现才是 `OBJECT_RESOLVE_E_CYCLE`；超过深度上限是
  `OBJECT_RESOLVE_E_DEPTH`；断链、目标不存在、空指针、算术溢出各有独立状态
  / **cycles and "chain too deep" shared one failure**: `object_resolve()` used
  a single `depth >= OBJECT_FRAME_DEPTH_MAX` test, so a legal but long chain was
  reported as a cycle, and the two situations needed different fixes but looked
  identical. Visited wires are now recorded and only a repeat reports
  `OBJECT_RESOLVE_E_CYCLE`; exceeding the limit reports
  `OBJECT_RESOLVE_E_DEPTH`; a broken frame, a missing target, a null pointer and
  arithmetic overflow each have their own status
- **命令、世界解算与实测状态混为一体**：执行层此前把
  `object_resolve()` 得到的世界速度积分进相对 `frame` 的 `state.position`，
  参照系自身的位移会凭空变成物件自己的相对位移；`state.linear` 与
  `state.angular` 又从未由执行层更新。现在内部命令明确保存为 `cmd_motion`，
  执行层只积分本物件相对 `frame` 的命令速度并更新实测速度字段，世界视角只由
  `object_resolve()` 返回，不写回本地状态
  / **command, world resolution, and measured state were conflated**: the
  executor integrated the world velocity returned by `object_resolve()` into a
  `state.position` relative to `frame`, causing the frame's displacement to
  become the object's own relative displacement; `state.linear` and
  `state.angular` were never updated. Commands are now held explicitly as
  `cmd_motion`; the executor integrates only the object's command relative to
  `frame` and updates measured velocity fields, while the world view is returned
  only by `object_resolve()` and never written back into local state
- **刚体速度解算遗漏 `ω × r`**：旧实现只旋转并相加线速度和角速度，挂在
  自转参照系半径 `r` 处的物件不会获得切向速度。现在逐级旋转线速度、角速度
  与实测相对位置，并以 checked Q32.32 算术加入 `ω_F × r`；参照系原点位移
  也随链上移，避免更高层围绕错误原点旋转
  / **rigid-body twist resolution omitted `omega x r`**: the old code only
  rotated and added linear and angular velocities, so an object at radius `r`
  on a rotating frame acquired no tangential velocity. Resolution now rotates
  linear velocity, angular velocity, and measured relative position at each
  level, adds `omega_F x r` with checked Q32.32 arithmetic, and carries frame
  origins upward so higher levels rotate about the correct origin
- **`object_set_state()` 保留旧轨迹的积分余数**：外部改写位姿后，下一条轨迹
  会继承改写前尚未补齐的 sub-LSB 零头，使相同新位姿和相同新命令因历史不同
  得出不同结果。现在改写状态时清空三个 `carry` 分量
  / **`object_set_state()` kept the previous trajectory's integration carry**:
  after an external pose write, the next trajectory inherited sub-LSB remainder
  from the old one, making identical new pose and command depend on history.
  All three carry components are now cleared when state is written
- **事件的 `dof` 尾部会进入模型并顺参照链累加**：`object_submit()` 照抄
  全部 6 个 `motion[]` 分量，而事件只声明了前 `dof` 个 —— 尾部可能是上一条
  命令的残值或未初始化的栈内容。`object_resolve()` 又按 6 轴累加参照链，
  于是一个 `dof = 1` 的物件能把自己「没被命令的角速度」加进子物件的世界
  运动。现在接受时把 `dof` 之外的分量归零：声明之外的字段不进入模型
  / **the `dof` tail entered the model and accumulated along the frame chain**:
  `object_submit()` copied all six `motion[]` components while an event declares
  only the first `dof`. The tail could hold the previous command's leftovers or
  uninitialised stack content, and `object_resolve()` accumulated all six axes
  along the chain — so a `dof = 1` object could add angular velocity it was
  never commanded into a child's world motion. The components outside `dof` are
  now zeroed on acceptance: what was not declared does not enter the model
- **能力申报来者不拒，且申报过的 `max_rate` 从不被检查**：`object_describe()`
  接受 `dof > MOTION_DOF_MAX`、区间反向（`limit_min > limit_max`）、负速率与
  负质量；`object_capability()` 随后把它们原样返回。申报的速率上限在任何
  代码路径上都不产生效果，等于又一处死字段。现在申报会被校验，非法申报
  **整体拒绝且不留半份记录**（`object_capability()` 继续返回 `false`）；
  `dof` 之外的轴清零；命令超出已申报的非零 `max_rate` 时返回新增的
  `MOTION_E_LIMIT`。幅值判定对 `INT64_MIN` 单独处理，避免取负溢出绕过闸门
  / **capability declarations were accepted unchecked, and a declared
  `max_rate` was never enforced**: `object_describe()` accepted
  `dof > MOTION_DOF_MAX`, inverted intervals, and negative rates or mass, and
  `object_capability()` handed them straight back. A declared rate limit had no
  effect on any code path — another dead field. Descriptions are now validated
  and an invalid one is **refused as a whole, leaving no partial record**
  (`object_capability()` keeps returning `false`); axes outside `dof` are
  zeroed; and a command exceeding a declared non-zero `max_rate` returns the new
  `MOTION_E_LIMIT`. The magnitude test handles `INT64_MIN` separately so that
  negating it cannot slip past the gate
- **Q32.32 算术未定义行为**：速度积分此前直接计算有符号 64 位
  `velocity * period_ns + carry`。例如 Q32.32 的 3 m/s 乘 1 秒周期得到
  `12,884,901,888,000,000,000`，超过 `INT64_MAX`，会进入 C 有符号溢出
  未定义行为。新增 `base/fixed.c` checked 算术层；速度积分先把速度分成
  整数项与绝对值小于 `1e9` 的余数项，分别计算后合并，不使用 128 位除法，
  也不引入 `__divti3`。加、减、乘二、Q32.32 乘法、参照链累加、四元数
  旋转与位置累计全部改为显式报告溢出；单步三个位置轴先在临时值中完成，
  任一轴失败时不提交半步状态
  / **undefined behavior in Q32.32 arithmetic**: velocity integration directly
  evaluated signed 64-bit `velocity * period_ns + carry`. At 3 m/s in Q32.32
  and a one-second period, the product is `12,884,901,888,000,000,000`, beyond
  `INT64_MAX`, invoking signed-overflow UB. A checked arithmetic layer now
  decomposes velocity into a whole term and a remainder below `1e9`, avoiding
  both signed overflow and 128-bit division helpers. Checked add, subtract,
  double, Q32.32 multiply, frame accumulation, quaternion rotation and position
  accumulation now fail explicitly; all position axes commit atomically only
  after the complete step succeeds
- **宿主边界测试与 UBSan 陷阱门禁**：新增 `make host-test` 与
  `make sanitize`，覆盖 `INT64_MIN/MAX`、3 m/s × 1 s、carry 边界、周期上界、
  正负 Q32.32 乘法和 1 ms/3 ms 余数进位等价性
  / **host boundary tests and UBSan trap gate**: `make host-test` and
  `make sanitize` cover `INT64_MIN/MAX`, 3 m/s × 1 s, carry boundaries, the
  period limit, signed Q32.32 multiplication, and 1 ms/3 ms remainder-carry
  equivalence
- **`make check` 的失败门禁一直是空转**：自检行 `failures = N` 与压力测试行
  `bench failures = N` 两处匹配用的都是无限定子串，`failures = 1` 会命中
  `bench failures = 0` 里包含的 `failures = 0`，于是 **自检有任何失败，整个门禁
  都报通过**；反过来压力测试那条规则永远不可能单独失败。现改为行首锚定
  （`^  failures = 0$` / `^  bench failures = 0$`），并在失败时把命中的
  `FAIL` 行打印出来，而不是只说一句「失败」
  / **`make check`'s failure gate never actually fired**: both the self-test
  line `failures = N` and the stress line `bench failures = N` were matched with
  unanchored substrings, so `failures = 1` matched the `failures = 0` inside
  `bench failures = 0` — any number of self-test failures still reported a
  pass, and the stress-test rule could never fail on its own. Both patterns are
  now line-anchored, and a failure prints the `FAIL` lines it found
- **速度积分单向漂移**：每步 `v * period_ns / 1e9` 各自截断到最低位，
  误差恒为同号，随步数线性累积 —— 3 m/s、100 Hz 走一秒后位置是
  `2.99999993` 而不是 `3`，`>> 32` 取整印出来是 `2` m。改为**余数进位**：
  不足一个最低位的零头留在物件侧的 `carry[3]` 里，下一步补上，
  因此不同周期的积分路径给出逐比特相同的结果
  / **unidirectional drift in velocity integration**: each step truncated
  `v * period_ns` to the least significant bit independently, so the error kept
  its sign and grew linearly with step count — 3 m/s at 100 Hz for one second
  landed on `2.99999993` m, and the truncating readout printed `2`. Integration
  now uses **remainder carry**: the sub-bit remainder lives on the object side
  in `carry[3]` and is applied to the next step, so paths with different periods
  give bit-identical results
- **`object_plug()` 拒绝超长周期**：`OBJECT_PERIOD_NS_MAX`（1 s）为执行模型
  给出明确上界；算术安全不再依赖该上界，而由 checked fixed-point 层独立保证
  / **`object_plug()` refuses over-long periods**: `OBJECT_PERIOD_NS_MAX`
  (1 s) is an explicit execution-model bound; arithmetic safety no longer
  relies on it and is enforced independently by the checked fixed-point layer
- **新鲜度判定用的是上一次 `object_run` 的旧节拍**：`object_submit()` 读的
  「现在」是执行时钟 `exec_now_ns`，只在 `object_run()` 里更新。两次运行之间
  提交的命令，无论实际迟到多久，看到的都是同一个过期时刻 —— 一个早该过期的
  命令可以无限期地被接受，而一个刚刚发出的命令却可能被判为「发出于未来」。
  现在提交时刻由调用者显式给出：`base_apply(now_ns, ev)` /
  `object_submit(w, now_ns, ev)`；基座不保存它，物件也不缓存它
  / **freshness judged against a stale execution beat**: `object_submit()`
  read `exec_now_ns`, which only `object_run()` ever updated — so every command
  submitted between two runs was judged against the same obsolete instant.
  A command could be accepted long after it should have expired. The submission
  instant is now an explicit argument: `base_apply(now_ns, ev)` and
  `object_submit(w, now_ns, ev)`; neither the base nor the object stores it
- **执行时钟可回退**：`object_run(now_ns)` 此前不检查 `now_ns` 是否小于
  上一次的值，回退时每个物件仍会各走一步，时间上「倒退」了而
  运动上「前进」了。现返回 `object_run_status_t`，回退返回
  `OBJECT_RUN_E_CLOCK_ROLLBACK` 且**不推进任何物件**
  / **the execution clock could run backwards**: `object_run(now_ns)` never
  compared `now_ns` with the previous instant, so a rollback still stepped
  every object — time went back, motion went forward. It now returns
  `object_run_status_t` and refuses a rollback with
  `OBJECT_RUN_E_CLOCK_ROLLBACK` without advancing any object
- **调度时间加法回绕**：`now_ns + period_ns` 与 `next_due_ns + period_ns`
  直接相加，接近 `UINT64_MAX` 时会回绕成一个很小的值，下一次到期就落在过去，
  运动环退化为「每拍都跑」。现全部经 `time_add_checked()`，回绕返回
  `OBJECT_RUN_E_TIME_OVERFLOW`，并以**两遍制**提交：第一遍只算排期，
  第二遍才写状态，因此失败不会留下前半张表已推进的状态
  / **scheduling additions wrapped around**: `now_ns + period_ns` and
  `next_due_ns + period_ns` were plain additions; near `UINT64_MAX` they
  wrapped to a tiny value, putting the next due instant in the past and
  degenerate a motion loop into "step on every call". Both now go through
  `time_add_checked()` and report `OBJECT_RUN_E_TIME_OVERFLOW`. Commit is
  two-phase — the first pass only computes deadlines, the second writes state —
  so a refusal cannot leave half the table advanced
- **物件首次被看见时凭空积分一个周期**：`next_due_ns == 0` 的物件被当作
  「已到期」，插上就立刻走一步，位置里因此多出一段从未经过的时间（约
  100 Hz 下 3 m/s 即 3 cm 的免费位移）。首次现在只排期，不积分
  / **an object was integrated for free the first time it was seen**: a
  `next_due_ns == 0` object counted as due and stepped immediately at plug-in.
  The first sighting now only schedules; it does not integrate
- **实机循环混用两条时间轴**：`kmain.c` 把 `arch_ticks() * NS_PER_TICK`
  直接喂给执行层，而自检/基准已把执行时钟推到 500 ms 之后。ARCH 节拍计数从
  0 起，两个时间轴一错位就是一次**真实的时间回退**，执行层正确地拒绝它，
  物件从此不再前进。新增只读 `object_now_ns()`，实机循环改为在其上加
  本循环实测的节拍增量，提交时刻同样取自执行层时间轴
  / **two different timelines mixed in the live loop**: `kmain.c` fed
  `arch_ticks() * NS_PER_TICK` straight to the execution layer, while
  verification and benchmarks had already pushed the execution clock past
  500 ms. The ARCH tick counter starts at zero, so the mismatch is a **real
  time rollback**; the new guard correctly refused it, and nothing moved
  again. A read-only `object_now_ns()` was added and the live loop now advances
  the execution clock by the measured tick delta; submission instants come from
  that same timeline

### Added / 新增

- **四足步态：支撑脚世界静止**（设计决定 40）：`brain/quadruped.c` 实现对角小跑，八条接线（四条腿 × 髋膝）。**关键恒等式** `stride = v·duty·T_cycle`、`ω = v·duty/stride` —— 早先取 `ω = v/stride` 导致脚后退快于身体前进，**必然打滑**（命令目标 32 mm 滑移）。修正后命令目标**世界滑移精确为 0**。顺带修掉 `frac_q` 用定点除法求整数部分（相位永不推进、四腿恒在支撑相）与抬脚断言被启动姿态污染两个缺陷。证据：`tests/host/test_quad.c`
  / **quadruped gait with world-stationary stance feet** (decision 40): `brain/quadruped.c` implements a trot over eight wires. **The identity** `stride = v·duty·T_cycle`, `ω = v·duty/stride` — the earlier `ω = v/stride` made the foot retreat faster than the body, **guaranteeing slip** (32 mm on the commanded target). After the fix the commanded target's **world slip is exactly zero**. Two more defects fell out: `frac_q` asked the fixed-point divide for an integer part (phase never advanced, all legs永 in stance) and the lift assertion was polluted by the start-up pose. Evidence: `tests/host/test_quad.c`
- **大脑成为可选层**（设计决定 41）：`BRAIN=minimal|robot`。发布镜像不再无条件链入参考大脑 —— 此前 `donos.bin` 含 `leg_ik`/`gait_step`/`quad_step` 而 kmain 从未调用。新增 `make check-brain-variants`，在**两个架构**上分别断言符号集
  / **the brain becomes an optional layer** (decision 41): `BRAIN=minimal|robot`. The release image no longer links the reference brain unconditionally — it used to contain `leg_ik`/`gait_step`/`quad_step` while kmain never called them. New `make check-brain-variants` asserts the symbol set on **both architectures**
- **形态无关控制探针**（`tests/host/probe_formblind.c`）：同一份探针代码、同一组参数，驱动线速度轴（dof=1）与角速度轴（dof=6）两种互不相干的形态，两者都精确收敛；探针**刻意不读** `unit`（最接近身份的自述字段）。**定位必须说清**：它证明的是**基座 + 标准的下界**，不是大脑的写法示范 —— 本体论第 3 条要求大脑知道形态与用途，把探针当大脑范式会取消物件与大脑之间的直连通道
  / **form-blind control probe** (`tests/host/probe_formblind.c`): one probe implementation with one parameter set drives a linear axis (dof=1) and an angular axis (dof=6) to their targets exactly, and deliberately ignores `unit`, the closest thing to an identity field. **Its status must be stated**: it proves a **lower bound on the base plus the standard**, not how brains should be written — the third ontological statement requires brains to know form and purpose, and treating the probe as a brain template would abolish the direct object-to-brain channel
- **多关节协调：两连杆腿的步态、正运动学与可达性不变量**（设计决定 39）：髋与膝是两条独立接线、参照系串联，各有一个位置环。新增 `brain/kinematics.c`（平面二连杆正运动学 + 可达性），`brain/gait.c`（只产生目标角的相位发生器）。**足端位置由实测角度算出**，不是命令角度。测试跑 3 秒、300 个采样点，断言足端始终落在几何可达环 `[|l1−l2|, l1+l2]` 内、在 x 与 y 都真的移动、两关节按相位差运动而非同步，并验证替换步态后基座仍只认识两条接线。**同时修掉一个真实缺陷**：控制环把 `frame` 写死为世界，串联关节的第二级无法指定参照系；现在参照系存在环里可设置，无效时整次安装失败
  / **multi-joint coordination: a two-link gait, forward kinematics and a reachability invariant** (decision 39): hip and knee are independent wires with chained frames, each with its own position loop. Add `brain/kinematics.c` (planar two-link forward kinematics plus reachability) and `brain/gait.c` (a phase generator that produces target angles only). **The foot position is computed from measured angles**, not commanded ones. The test runs three seconds and 300 samples and asserts the foot always stays inside the reachable ring `[|l1-l2|, l1+l2]`, really travels in both x and y, the joints move with a phase offset rather than in lockstep, and a replacement gait leaves the base knowing only two wires. **A real defect was fixed too**: the control loops wrote `FRAME_WORLD` unconditionally, so a chained joint could not choose its frame; the frame now lives in the loop and an invalid one fails the whole install
- **控制律热插拔：换命令来源，不搬状态**（设计决定 38）：新增 `brain/handover.c`，速度环与位置环可在运行中互换，同一个物件、同一条接线、同一个基座。**接口刻意没有「导出/导入控制器状态」**——一旦允许迁移，就必然有人把位姿也搬过去，大脑于是开始替基座保存信息。三条纪律：换控制器这个动作本身不碰物件（实测位置逐位相同）；新控制器第一拍只记时刻不发命令；安装失败保留原控制器。证据：`tests/host/test_handover.c`（16 条断言）
  / **control-law hot swap: replace the source, migrate nothing** (decision 38): `brain/handover.c` lets the speed loop and the position loop be exchanged at runtime on the same object, the same wire and the same base. **The interface deliberately has no export or import of controller state** — once migration is allowed, someone migrates the pose too and the brain starts keeping information for the base. Three rules: the swap itself does not touch the object (measured position is bit-identical); the new controller's first cycle records the time and commands nothing; a refused install keeps the previous controller. Evidence: `tests/host/test_handover.c` (16 assertions)
- **DONOS-MO-1 设备无关接口标准 + 一致性套件**（设计决定 37）：`drivers/include/mo_standard.h` 规定数值约定（全 Q32.32、SI 单位、纳秒单调时间、方向即符号）、必须提供的接口（`set_velocity`、覆盖全部字段的 `sample`）与八条行为条款（S-1 先申报、S-2 拒绝而非钳制、S-3 实测独立、S-4 失效诚实、S-5 单位不泄漏、S-6 无类型、S-7 首次不积分、S-8 热拔插）。**标准里没有设备类型字段**：一旦有 `type = wheel / joint`，基座就要理解这些名字，新设备就变成内核改动。一致性由 `tests/host/conformance_mo.c` 机检 —— 同一份**设备无关**套件跑两种互不相关的实现（线速度 dof=1、角速度 dof=6）都通过；套件还自己打印它覆盖不到的 D-3（不阻塞），不把评审义务伪装成已测
  / **DONOS-MO-1, a device-agnostic interface standard with a conformance suite** (decision 37): `drivers/include/mo_standard.h` defines the numeric rules (Q32.32 only, SI units, monotonic nanosecond time, direction is a sign), the required interface (`set_velocity` and a `sample` that overwrites every field), and eight behavioural clauses (S-1 declare first, S-2 refuse rather than clamp, S-3 measured is independent, S-4 failure is honest, S-5 no unit leak, S-6 no type, S-7 first sighting schedules, S-8 hot-plug safe). **The standard carries no device-type field**: a `type = wheel / joint` field would force the base to understand those names and turn every new device into an upstream change. Conformance is machine-checked by `tests/host/conformance_mo.c`: one **device-agnostic** suite runs two unrelated implementations (linear dof=1, angular dof=6) and both pass; the suite also prints the D-3 (no blocking) clause it cannot reach instead of dressing a review obligation up as tested
- **车轮与关节适配器：单位换算只在适配层**（设计决定 36）：`drivers/motion/wheel_adapter.c` 把 m/s 换算成电机计数（轮径、减速比、编码器每转计数），`drivers/motion/joint_adapter.c` 把 rad/s 换算成关节电机计数（每弧度计数、零位偏移、安装方向）。**一条接线一个关节**：六轴机械臂是六条接线、参照系逐级传递，不是一条 `dof=12` 的超宽命令。方向由符号表达，没有「倒车指令」。零半径/零计数被拒绝而非除零。证据：`tests/host/test_wheel.c`（1 m/s、r=0.1 m、1000 计数/转 → 约 1591.55 计数/秒；减速比 2 翻倍）与 `tests/host/test_joint.c`（肩+肘串联解算出的世界角速度 1+0.5=1.5 rad/s，而基座不知道这两条线属于同一条手臂）
  / **wheel and joint adapters: unit conversion only in the adapter** (decision 36): `drivers/motion/wheel_adapter.c` converts m/s into motor counts (radius, gear ratio, counts per revolution) and `drivers/motion/joint_adapter.c` converts rad/s into joint motor counts (counts per radian, zero offset, mounting direction). **One wire is one joint**: a six-axis arm is six wires chaining transitively, not one `dof=12` command. Direction is a sign, with no reverse command. Zero radius or zero counts is refused rather than divided by. Evidence: `tests/host/test_wheel.c` (1 m/s at r=0.1 m with 1000 counts/rev becomes about 1591.55 counts/s; gear 2 doubles it) and `tests/host/test_joint.c` (a shoulder plus elbow chain resolves to 1+0.5 = 1.5 rad/s while the base never learns the two wires belong to the same arm)
- **实测来自真实设备，不再是命令的副本**（设计决定 35）：新增 `base/include/motion_device.h` 与 `object_attach_device`/`detach_device`/`has_device`。挂上设备后执行层把命令交给 `set_velocity`、用 `sample` 读回实测，并且不再自己积分；采样失败保持上次实测而不报零；实测字段只能来自设备。新增 `fixed_div_checked`：Q32.32 除法用 96 位移位相减实现，因为 `(a << 32) / b` 会溢出，而 `__int128` 除法会调用 `__udivti3` —— 裸机链接里没有它。证据：`tests/host/test_device.c`（命令 1 m/s、设备只跑 0.2 m/s，实测必须是 0.2，监视器首次报出真实偏差）
  / **measured state comes from a real device, not from a copy of the command** (decision 35): add `base/include/motion_device.h` with `object_attach_device`/`detach_device`/`has_device`. With a device attached the execution layer hands the command to `set_velocity`, reads the measurement back through `sample`, and no longer integrates by itself; a failed sample keeps the last measurement instead of reporting zero; measured fields may only come from the device. Add `fixed_div_checked`: Q32.32 division as 96-bit shift-and-subtract, because `(a << 32) / b` overflows and an `__int128` division emits `__udivti3`, which the freestanding link does not have. Evidence: `tests/host/test_device.c` (a 1 m/s command against a device that only reaches 0.2 m/s must report 0.2, and the monitor reports a real drift for the first time)
- **发布镜像不再含证据代码，并新增 `check-slim` 门禁**（设计决定 34）：`make` 构建**发布镜像**（`SELFTEST=0`，默认），`make SELFTEST=1` 构建**证据镜像**，输出到 `build/<arch>/` 与 `build/<arch>/selftest/` 互不覆盖。发布镜像不链接 `verify.c`、`bench.c`、`brain_verify.c`、`monitor_verify.c`、`mmu_verify.c` 与故障探针。**装保护与验证被拆开**：x86_64 的 NX / 4 KiB 拆分 / WP 与 riscv64 的 Sv39 建表移入无条件路径 `arch_mmu_enable()` / `arch_mmu_init()`，自检只验证同一条路径的结果 —— 否则「自检通过」只证明自检版本的隔离。`make check-slim` 断言发布镜像无自检符号、体积更紧、能启动并跑完 live 演示。实测 x86_64 代码段 69,632 → 24,576 字节、加载体积 208,608 → 135,188；riscv64 代码段 53,248 → 16,384、加载体积 139,360 → 73,816。`make check` 仍跑全部 13 部分自检与长期运行/中断风暴
  / **the release image no longer carries evidence code, gated by `check-slim`** (decision 34): `make` builds the **release image** (`SELFTEST=0`, the default) and `make SELFTEST=1` builds the **evidence image**, in `build/<arch>/` and `build/<arch>/selftest/` so neither overwrites the other. The release image does not link `verify.c`, `bench.c`, `brain_verify.c`, `monitor_verify.c`, `mmu_verify.c` or the fault probes. **Installing protection is separated from verifying it**: x86_64's NX, 4 KiB split and WP and riscv64's Sv39 table build moved onto the unconditional path `arch_mmu_enable()` / `arch_mmu_init()`, and the self-test only verifies that same path's result — otherwise "the self-test passes" would only prove the isolation of the self-test build. `make check-slim` asserts no self-test symbols, a tighter size budget, and that the image boots and completes the live demonstration. Measured: x86_64 text 69,632 → 24,576 bytes and load size 208,608 → 135,188; riscv64 text 53,248 → 16,384 and load size 139,360 → 73,816. `make check` still runs all 13 self-test sections plus endurance and interrupt-storm
- **x86_64 完整 W^X：2 MiB 大页拆成 4 KiB 页**（设计决定 33）：`arch_mmu_split_kernel()` 在 `0x73000` 建 4 KiB 页表替换 `PDE[0]`，按段赋权 —— `.text` = R|X、`.rodata` = R、`.data`/`.bss`/栈 = R|W、低 1 MiB（页表与 PVH 引导信息）= R|W，其余地址不建立映射。链接脚本新增段边界符号。**证据是内核自己段上的两条真实违规**：写 `.text` 得到 #PF `error=0x03`（CR2=0x101000），从 `.data` 取指得到 `error=0x11`（CR2=0x123d20），两者之后均恢复正常执行。至此两架构都做到完整 W^X，不再是「部分 NX」
  / **x86_64 full W^X: the 2 MiB page split into 4 KiB pages** (decision 33): `arch_mmu_split_kernel()` builds a 4 KiB page table at `0x73000` and installs it as `PDE[0]`, assigning permissions per section — `.text` = R|X, `.rodata` = R, `.data`/`.bss`/stack = R|W, the low 1 MiB (page tables and PVH boot information) = R|W, and every other address unmapped. The linker script now exports section boundaries. **The evidence is two real violations against the kernel's own sections**: a write to `.text` gives #PF `error=0x03` (CR2=0x101000) and an instruction fetch from `.data` gives `error=0x11` (CR2=0x123d20), with normal execution resuming after both. Both architectures now reach full W^X rather than a partial NX
- **并发模型显式声明与单核门禁**（`make check-single-core`）：把「目前只支持单核」从形容词变成可证伪的事实。门禁断言三件事 —— 源码中不出现 `__atomic`/`_Atomic`/`spinlock`/`mutex`/`memory_order`/`__sync_` 等并发原语；两架构中断入口（`idt.c`/`isr.asm`/`trap.c`/`traps.S`）不调用 `object_run`/`base_apply`/`object_step`；中英文设计文档都含并发模型章节。设计文档新增 §9 说明四条具体含义与进入 SMP 的前置条件。**可证伪性实测**：注入 `_Atomic` 或在 riscv 定时器中断里调用 `object_run`，门禁分别报红并指出文件名与行号
  / **explicit concurrency model with a single-core gate** (`make check-single-core`): turns "single-core only" from an adjective into a falsifiable fact. The gate asserts three things — no concurrency primitive (`__atomic`, `_Atomic`, `spinlock`, `mutex`, `memory_order`, `__sync_`) appears in the sources; the interrupt entry points on both architectures (`idt.c`, `isr.asm`, `trap.c`, `traps.S`) never call `object_run`, `base_apply` or `object_step`; and both design documents carry a concurrency-model section. A new §9 records the four concrete meanings and the prerequisites for entering SMP. **Falsifiability measured**: injecting `_Atomic`, or calling `object_run` from the riscv timer interrupt, turns the gate red with the offending file and line
- **长期运行、中断风暴与监视处置证据**（`base/bench.c`，双架构门禁标记 `endurance ticks` / `storm ticks`）：1000 个调度节拍（10 s 执行层时间）同时进行 1000 次监视轮询，期望值全部从余数进位的精确模型手算 —— 3 m/s 跑 10 s 精确落在 30 m、限位轴精确停在 +4 m 且其后 600 拍整步拒绝、姿态经 1000 次归一化后仍是单位四元数、第 300 拍拔线后故障恰好上报一次而幸存者被注视到最后一拍。中断风暴把节拍临时升到 8000 Hz，判据是「突发耗掉的计数远小于额定频率跑同样拍数的当量」（8 倍余量，仍与「频率没变」相差 10 倍），随后确认节拍频率与执行层都恢复
  / **endurance, interrupt-storm and monitor-disposition evidence** (`base/bench.c`, gate markers `endurance ticks` / `storm ticks` on both architectures): 1,000 scheduled ticks (10 s of execution-layer time) run alongside 1,000 monitor polls, with every expectation hand-derived from the exact carry model — 3 m/s for 10 s lands exactly on 30 m, the limited axis holds exactly at +4 m and refuses the following 600 steps, the pose is still a unit quaternion after 1,000 renormalisations, and the wire pulled at tick 300 is reported exactly once while the survivor stays watched to the last poll. The storm temporarily lifts the tick rate to 8000 Hz; the criterion is that the burst consumes far fewer counts than the nominal rate would need for the same tick count (8× headroom, still 10× below "the rate never changed"), and both the tick rate and the execution layer must recover afterwards
- **修复 riscv64 静态初值被引导清零抹掉**（设计决定 32）：`.data` 与 `.bss` 共用一个输出段时，`__bss_start` 曾被定义在 `.data` 开头，`boot.S` 的清零循环因此抹掉所有非零静态初值。第一次显形是节拍宽度被清零导致的无限中断风暴（45 秒内节拍数从 4 千涨到 700 万，主循环饿死）。链接脚本现把零初始化区独立标出，`arch_timer_init()` 显式核对初值仍存在并打印门禁可抓的标记；把升频原语改成空操作会让风暴判据立刻报红
  / **fix: riscv64 static initialisers were erased by the boot clear** (decision 32): with `.data` and `.bss` sharing one output section, `__bss_start` was defined at the start of `.data`, so the zeroing loop in `boot.S` wiped every non-zero static initialiser. It first showed up as an infinite interrupt storm caused by a zeroed tick width (tick count grew from four thousand to seven million in 45 seconds while the main loop starved). The linker script now marks the zero-initialised region separately and `arch_timer_init()` verifies the initial value survived, printing a gate-readable marker; turning the frequency primitive into a no-op turns the storm criterion red immediately

- **角速度积分到姿态与行程限位策略**（设计决定 31）：dof=6 命令的角分量按 `q̇ = ½ ω ⊗ q` 积分进姿态并逐步归一化（ω 按参照系坐标表达，与 `object_resolve` 沿链旋转命令角速度的约定一致；归一化用保符号的整数平方根）。申报了 `[limit_min, limit_max]`（两者不同时为 0）的轴在积分处生效：越界拒绝整步，物件停在最后一次界内位置，被拒的步仍计入执行。任一轴积分溢出或归一化失败同样整步拒绝。新增宿主门禁 `tests/host/test_quat.c`（期望值全部手算，含经 `object_run` 的端到端旋转与限位拒绝），接入 `make host-test` 与 `make sanitize`
  / **angular rate integrated into attitude with a travel-limit policy** (decision 31): the angular components of a dof=6 command integrate into the attitude as `q̇ = ½ ω ⊗ q` with per-step renormalisation (ω expressed in frame coordinates, matching how `object_resolve` rotates commanded angular velocity along the chain; normalisation uses a sign-preserving integer square root). A declared `[limit_min, limit_max]` (not both zero) binds during integration: a crossing refuses the whole step, the object holds at its last in-range position, and refused steps still count as executed. Integration overflow or failed normalisation refuses the step as well. New host gate `tests/host/test_quat.c` (all expectations hand-computed, including end-to-end rotation and limit refusal through `object_run`), wired into `make host-test` and `make sanitize`

- **两架构真实 MMU 违规访问故障注入**：x86_64 的只读写入触发 error=0x03、NX 页取指得到 0x11，CR2 与保存 RIP 精确匹配后恢复；riscv64 的 R-only 写入得到 scause=15，RW/NX 页取指得到 scause=12，按精确 sepc/stval 恢复。页表位断言不再被冒充为硬件拦截证据
  / **real MMU fault injection on both architectures**: x86_64 verifies #PF 0x03 for read-only writes and 0x11 for NX instruction fetches with exact CR2/RIP matching; riscv64 verifies store fault 15 and instruction page fault 12 with exact stval/SEPC. Both recover to normal execution

- **体积与静态内存预算门禁**：`tools/size.sh` 以 ELF 已分配段统一计算两个架构的加载体积，并分别统计静态 RAM、静态栈与页表占用；`make check-size` 对 x86_64 执行 224 KiB 加载体积、192 KiB 静态 RAM、64 KiB 栈预算，对 riscv64 执行 160 KiB、192 KiB、72 KiB 预算。避免依赖当前无法识别 riscv64 ELF 的宿主 `objcopy`
  / **image and static-memory budget gate**: `tools/size.sh` uses allocated ELF sections for one cross-architecture load-size definition and separately accounts for static RAM, reserved stack and page tables. `make check-size` enforces x86_64 budgets of 224 KiB load size, 192 KiB static RAM and 64 KiB stack, and riscv64 budgets of 160 KiB, 192 KiB and 72 KiB, without depending on the host `objcopy` that cannot recognise the riscv64 ELF
- **可重复的尾延迟门禁**：满表 `object_run` 逐次记录 2,000 个样本，输出平均值、p50、p99、p99.9、最大值与 2 的幂直方图。`tools/bench.sh` 使用 QEMU `-icount shift=0,align=off,sleep=off` 建立可重复的指令级回归基线；门禁要求 p99.9 小于一个 100 Hz 节拍的 50%，最大值小于 75%。普通 QEMU 的宿主调度离群值仍作为诊断信息，但不能冒充函数 WCET；真实硬件仍需单独验收
  / **reproducible tail-latency gate**: a full-table `object_run` records 2,000 individual samples and reports average, p50, p99, p99.9, maximum and a power-of-two histogram. `tools/bench.sh` uses QEMU `-icount shift=0,align=off,sleep=off` for a reproducible instruction-level regression baseline; the gate requires p99.9 below 50% of one 100 Hz tick and maximum below 75%. Host-scheduling outliers from ordinary QEMU remain diagnostic evidence but are not presented as function WCET; real hardware still requires separate acceptance
- **MMU 隔离的第一步**（双架构均带 `mmu failures = 0` 门禁标记）：x86_64 置位 EFER.NXE，把 2 MiB 以上的 511 个大页设为非可执行，并置位 CR0.WP（2 MiB 粒度限制下代码与数据仍同页，不是完整 W^X）；riscv64 建立 Sv39 页表，`.text` R|X、`.rodata` R、`.data`/`.bss`/栈 R|W，并映射 UART 与 PCIe 两个设备大页。仍无 U 态、无大脑沙箱
  / **first step of MMU isolation** (both architectures, `mmu failures = 0` gate marker): x86_64 sets EFER.NXE, marks all 511 2 MiB pages above the kernel page non-executable, and sets CR0.WP (code and data still share page 0 at this granularity, so it is not full W^X); riscv64 builds Sv39 tables with .text R|X, .rodata R, .data/.bss/stack R|W and maps the UART and PCIe device windows. Still no user mode and no brain sandbox
- **基座之外的安全监视器**（`monitor/`，双架构自检 + 宿主边界测试）：`monitor_poll()` 不再调用 `object_run()`，调用者先推进执行层，再把 `object_run_status_t` 交给监视器观察。监视器只读现场、产出事件，从不调用 `base_apply`、从不写物件状态。目标侧与宿主侧测试共同核对轮询前后物件状态、执行时钟和步数完全不变；新增 `INT64_MIN` 实测速率测试，越界比较不再通过取绝对值引入有符号溢出。接线非预期消失只报告一次即注销
  / **out-of-base safety monitor** (per-architecture self-tests plus a host boundary test): `monitor_poll()` no longer calls `object_run()`; the caller advances execution and passes its `object_run_status_t` to the observer. The monitor reads the scene and emits events without calling `base_apply` or writing object state. Target and host tests require object state, the execution clock and the step count to remain unchanged across a poll. An `INT64_MIN` measured-rate case proves that the bound comparison no longer introduces signed overflow through absolute-value negation. Unexpected wire loss is reported once and then deregistered.
- **上层大脑与大脑热切换**（`brain/`，双架构各 14 条自检 + 实机演示）：一个大脑只是「一条普通接线 + 决策周期 + 只读目标与当前时刻的决策函数」，`base/base.c` 里连 `brain` 这个词都被 `make check-purity` 禁止。两个控制律不同的大脑 `cruise`/`shuttle` 在运行 2 秒时热切换：新大脑读物件自持的实测位置做出反向决策（1.989 m → 1.490 m，恰为 -0.5 m/s × 1 s），**没有任何交接物**
  / **upper brains and brain hot swap** (`brain/`, 14 assertions per architecture plus a live demonstration): a brain is just "an ordinary wire plus a decision period plus a decision function that reads only the target and the current instant", and the word `brain` is now forbidden inside `base/base.c` by `make check-purity`. Two brains with different control laws, `cruise` and `shuttle`, swap at two seconds: the new brain reads the object's own measured position and reverses (1.989 m to 1.490 m, exactly -0.5 m/s over 1 s), with **nothing handed over**
- **确定性模糊语料**（`tests/host/fuzz_base.c`，`make fuzz`，默认 20 万轮）：固定种子、可复现，覆盖 8 类操作（插拔、命令、命令尾部、姿态、能力申报、调度、解算），不变量由影子表独立对账。**可证伪性已实测**：把两处已修复缺陷放回去，语料分别报出数千次与上千次失败；真实代码 20 万轮零失败。诚实边界写在 Flaky 之外：`object_plug()` 的发布顺序窗口在单线程下是等价变异体，语料抓不到，也不声称抓到
  / **deterministic fuzz corpus** (`tests/host/fuzz_base.c`, `make fuzz`, 200k rounds by default): fixed seed, reproducible, covering 8 operation classes (plug, unplug, command, command tail, pose, capability, scheduling, resolve), with invariants cross-checked against a shadow table. **Falsifiability was measured**: putting two fixed defects back produced thousands and over a thousand failures respectively, while the real code passes 200k rounds. The honest limit is recorded too: the `object_plug()` publish-order window is an equivalent mutant under single-threaded execution, so the corpus cannot reach it and does not claim to
- **接线世代纪律宿主白盒测试**（`tests/host/test_wire.c`，20 条）：直接包含 `base/base.c` 把接线表推到世代耗尽的边界，不再需要跑四十亿次热插拔；覆盖世代递增、复用不复活、耗尽即退役、全表耗尽报满、高地位别名拒绝、世代/槽位伪造拒绝、越界槽位拒绝、表满等
  / **wiring-generations host white-box test** (`tests/host/test_wire.c`, 20 assertions): includes `base/base.c` directly to push the wiring table to the generation-exhaustion edge, avoiding four billion hot-plugs; covers increasing generations, reuse without resurrection, retirement on exhaustion, exhaustion reporting, high-bit alias rejection, generation/slot forgery rejection, out-of-range rejection, and a full table
- **热插拔发布顺序验证段**（`base/verify.c` 第十三部分，双架构各 9 条）：旧占用者的命令数、位姿、能力申报、事件数与步数都不会泄漏到复用槽位的新占用者，新占用者带着自己声明的 unit 与周期出现
  / **hot-plug publish-order section** (`base/verify.c`, part 13, 9 assertions per architecture): a reused slot's new occupant inherits none of the previous occupant's command, pose, capability, event count or step count, and appears with its own declared unit and period
- **姿态合法性与解算成因验证段**（`base/verify.c` 第十二部分，双架构各 12 条）：
  全零姿态被接受为「未申报」、(2,0,0,0) 被拒、(1,1,0,0) 被拒、`INT64_MAX`
  分量被拒且不触发溢出、被拒姿态不扰动已有状态、合法单位四元数被接受并可读回、
  死接线报 `NO_OBJECT`、空指针报 `INVAL`、离开的参照系报 `BROKEN_FRAME`、
  两物件互指报 `CYCLE`、合法但过长的链报 `DEPTH` 而**不是** `CYCLE`
  / **pose validity and resolve-failure section** (`base/verify.c`, part 12,
  12 assertions per architecture): an all-zero pose is accepted as undeclared,
  (2,0,0,0) refused, (1,1,0,0) refused, an `INT64_MAX` component refused without
  overflow, a refused pose leaving the previous state untouched, a proper unit
  quaternion accepted and read back, a dead wire reporting `NO_OBJECT`, a null
  pointer reporting `INVAL`, a departed frame reporting `BROKEN_FRAME`, two
  objects pointing at each other reporting `CYCLE`, and an over-long acyclic
  chain reporting `DEPTH` rather than `CYCLE`
- **命令 / 解算 / 实测分离验证段**（`base/verify.c` 第十一部分，双架构）：
  验证转动参照系的位置耦合项 `ω × r`、世界角速度继承、实测半径改变切向速度、
  相对静止物件不累计自己的位姿但仍解算出参照系的世界速度、执行层更新
  `state.linear` / `state.angular`，以及外部改写位姿后旧积分余数不会泄漏进新轨迹
  / **commanded / resolved / measured separation section** (`base/verify.c`,
  part 11, on both architectures): verifies the rotating-frame coupling term
  `omega x r`, inherited world angular velocity, measured radius controlling
  tangential speed, a relatively still object keeping zero local pose while
  resolving to its frame's world velocity, executor updates to `state.linear`
  and `state.angular`, and stale integration carry being cleared after an
  externally written pose
- **新鲜度验证段**（`base/verify.c`，第七部分）：零长度窗口拒绝、过期事件
  返回 `MOTION_E_DEADLINE`、端点回绕拒绝、边界 `now == deadline` 接受、
  未来事件拒绝 —— `MOTION_E_DEADLINE` 由此第一次成为可达路径。该段只使用
  自己的局部提交时刻，**不再依赖「前面的测试把执行时钟推到了约 106 ms」**，
  因此结论不随测试顺序漂移
  / **freshness verification section** (`base/verify.c`, part 7): zero-length
  window refused, expired event returns `MOTION_E_DEADLINE`, wrapping endpoint
  refused, boundary `now == deadline` accepted, event from the future refused —
  `MOTION_E_DEADLINE` is reachable for the first time. The section uses only its
  own local submission instants and **no longer depends on earlier tests having
  pushed the execution clock to about 106 ms**, so the verdict does not drift
  with test order
- **执行时钟安全验证段**（`base/verify.c`，第九部分）：正向推进被接受、
  回退被拒且不推进任何物件、同一时刻不算回退、插上后首次 `object_run`
  只排期不步进、下一周期边界恰好一步、空步数指针被拒、排期加法回绕被拒、
  被拒之后时钟仍可继续使用。全部在**两个架构**上实测
  / **execution-clock safety section** (`base/verify.c`, part 9): forward
  advance accepted, rollback refused without advancing anything, the same
  instant is not a rollback, the first `object_run` after plug-in only
  schedules, the next period boundary performs exactly one step, a null step
  counter is refused, a wrapping scheduling addition is refused, and the clock
  remains usable afterwards. Measured on **both architectures**
- **能力申报与 `dof` 尾部验证段**（`base/verify.c`，第十部分，两个架构各 21 条
  断言）：尾部归零、尾部不得顺参照链泄漏进子物件的世界运动、`dof` 越界拒绝、
  区间反向拒绝、负速率拒绝、负质量拒绝、被拒后仍为「未申报」、合法申报被接受、
  未激活轴清零、超速率命令返回 `MOTION_E_LIMIT`、恰好等于上限被接受、
  负方向同一判定、`INT64_MIN` 不能绕过闸门、被拒命令不扰动已接受运动、
  未申报能力的物件不设限
  / **capability and `dof`-tail verification section** (`base/verify.c`,
  part 10, 21 assertions on each architecture): the tail is normalised to zero,
  the tail cannot leak through the frame chain into a child's world motion,
  out-of-range `dof` refused, inverted interval refused, negative rate refused,
  negative mass refused, the object stays undeclared after refusals, a
  well-formed description is accepted, inactive axes are zeroed, an over-rate
  command is refused with `MOTION_E_LIMIT`, exactly-at-limit accepted, the same
  in the negative direction, `INT64_MIN` cannot bypass the gate, a refused
  command leaves the accepted motion untouched, and an object that declared
  nothing is not rate-limited
- **基座纯净性门禁 `make check-purity`**（纳入 `check-release`）：用符号名匹配
  断言 `base/base.c` 里不出现 `cap`、`limit_min`、`limit_max`、`max_rate`、
  `mass`、`orientation`、`position`、`described`、`still` —— 基座一旦开始
  理解这些名字，就不再是无状态函数了。该门禁已实测会**真的失败**
  （向副本注入 `object_capability_t cap` 即被捕获），不是空跑
  / **base-purity gate `make check-purity`** (part of `check-release`): symbol
  matching asserts that `base/base.c` never mentions `cap`, `limit_min`,
  `limit_max`, `max_rate`, `mass`, `orientation`, `position`, `described` or
  `still` — as soon as the base understands those names it is no longer a
  stateless function. The gate was shown to **actually fail** by injecting
  `object_capability_t cap` into a copy, so it is not a no-op

### Changed / 变更

- **句柄高位别名**：`WIRE_GEN` 右移后截断为 32 位，此前未校验高 16 位，
  对任意有效句柄置位高位即可得到一个同时有效、却与原文不同的别名。
  新增 `WIRE_CANONICAL_MASK`，`slot_of()` 拒绝非规范句柄；压力测试的
  伪造形状由 6 种增至 7 种，覆盖「活句柄 OR 高位」这一情形
  / **high-bit handle aliasing**: `WIRE_GEN` truncated after the shift and the
  top 16 bits were never checked, so ORing a high bit into any live handle
  produced a second handle that was also accepted. `WIRE_CANONICAL_MASK` now
  makes `slot_of()` reject non-canonical handles; the stress test covers seven
  forged shapes instead of six
- **CI 与 `make check` 的运行时符号门禁此前是空跑**：它禁止
  `__udivdi3`/`__umoddi3`，理由是「变量除数会产生 libcall」。实测在两个
  目标上都不成立 —— `rv64imac` 带 M 扩展、`x86_64` 有 `divq`，变量除数都
  编译成硬件指令，该规则从未触发。改为断言事实：裸机链接没有合成
  运行时库，镜像中**不得存在任何 undefined 符号**（`nm --undefined-only`）
  / **CI and `make check` division gate was a no-op**: it banned
  `__udivdi3`/`__umoddi3` on the theory that a variable divisor emits a libcall.
  That is false on both targets (`rv64imac` has the M extension, `x86_64` has
  `divq`), so it never fired. Replaced by the statement that actually holds: a
  bare link has no synthetic runtime library, so the image must carry **no
  undefined symbols** at all

### Added / 新增

- **GitHub 社区标准文件**：`SECURITY.md`（安全策略与**当前已实测的安全缺口**）、
  `SUPPORT.md`（求助渠道与项目边界）、根目录 `CONTRIBUTING.md`（指向完整指南）、
  `CITATION.cff`、`docs/README.md`（文档索引与术语对照）、`CODEOWNERS`、
  `.editorconfig`、Issue 模板 `config.yml`（禁用空白 Issue，指向安全与讨论）
  / **GitHub community standards**: `SECURITY.md` (policy plus **measured current
  gaps**), `SUPPORT.md` (help channels and project scope), root `CONTRIBUTING.md`
  (pointer), `CITATION.cff`, `docs/README.md` (index and glossary), `CODEOWNERS`,
  `.editorconfig`, and an issue-template `config.yml`
- **CI**：`.github/workflows/build.yml` 在两架构上构建并禁止 64 位除法运行时符号；
  `.github/workflows/verify.yml` 在 QEMU 中启动内核，断言自检零失败、压力测试零失败、
  每一项测量都出现、保护状态被自报；`.github/dependabot.yml` 只维护 Actions
  / **CI**: `build.yml` builds both architectures and forbids 64-bit division
  runtime symbols; `verify.yml` boots under QEMU and asserts zero self-test
  failures, zero stress failures, presence of every measurement, and a printed
  protection report; `dependabot.yml` maintains Actions only
- **`make check`**：本地与 CI 运行同一套门禁，断言跨架构一致性而非绝对性能数字
  / **`make check`**: the same gate locally and in CI, asserting cross-architecture
  consistency rather than absolute performance numbers
- 完整设计文档（中英双语）/ Full design document (bilingual)
- 贡献指南与行为准则 / Contributing guide and code of conduct
- Issue 与 PR 模板 / Issue and PR templates
- 引导路径文档（中英双语）/ Boot path documentation (bilingual),
  covering the PVH 32-bit entry, the 32→64 transition, and the
  file-backed writable segment requirement
- 基座实现：`base_init` / `base_apply` / `base_arrive` / `base_depart`，
  以及物件侧的 `object_init` / `object_plug` / `object_unplug` /
  `object_submit` / `object_is_still`
  / Base implementation and the object-side counterpart
- 启动自检：11 项断言覆盖运动语义、无效接线、无效参照系与越界自由度
  / Boot self-test: 11 assertions covering motion semantics, invalid
  wires, invalid frames, and out-of-range degrees of freedom
- 公共短类型头 `base/include/types.h`，让架构层不必依赖 `base.h`
  / A shared typedef header so the architecture layer need not depend on `base.h`
- 架构层：串口控制台、端口 I/O、IDT、8259 PIC 重映射、PIT 周期中断与开中断
  / Architecture layer: serial console, port I/O, IDT, 8259 PIC remap, PIT
  periodic interrupt and enabling interrupts
- **异常处理**：CPU 异常不再变成三重故障后静默停住，而是打印向量号、
  错误码与出错指令地址（`make FAULT_TEST=1` 可验证）
  / **Exception handling**: a CPU exception now prints its vector, error code
  and faulting instruction address instead of silently triple-faulting
  (`make FAULT_TEST=1` verifies this)
- **总线发现**：PCI 扫描找到真实设备，接线由此自动产生。此前接线靠测试
  代码手写 `object_plug` 造出来；现在来自硬件扫描。发现的 6 个设备
  （IDE、VGA、e1000 等）在 QEMU 上验证通过
  / **Bus discovery**: a PCI scan finds real devices and wiring arises from it.
  Earlier wiring was created by hand-written `object_plug` calls in tests; now
  it comes from scanning hardware. Six devices (IDE, VGA, e1000, ...) verified on QEMU

- **统一模型验证**（`base/verify.c`）：用同一套原语建一个「大脑」和两个
  「手脚」，验证基座无法区分它们 —— 大脑没有特权槽、换大脑与物件热插拔
  同机制、同一接线既是大脑又是可被驱动的物件
  / **Unified-model verification** (`base/verify.c`): a brain and two limbs built
  with the same primitive, showing the base cannot tell them apart — no
  privileged slot, brain swap uses the same mechanism as object hot-plug, and
  the same wire is both a brain and a drivable object
- `object_motion()`：读取物件某个自由度的运动量，供「大脑直接读现场」使用
  / `object_motion()`: read one degree of freedom of an object, so a newly
  attached brain can read the situation directly
- **双向接口契约**（设计文档 §3.6–3.8）：集中写清跨越基座边界的全部数据 ——
  发给物件的只有 `motion_event_t`，从物件只收 `unit` / `period_ns`，
  没有查询、没有状态上报；并说明「零个状态」为何是设计而非缺失
  / **Bidirectional interface contract** (design §3.6–3.8): all data crossing the
  base boundary in one place — only `motion_event_t` is sent to an object, only
  `unit` / `period_ns` are received from it, with no query and no state report;
  and why "zero states" is design rather than omission
- **物件符合性标准**（`docs/conformance.md`，中英双语）：R1–R8 八条要求及各自的
  验证状态；能力与状态的区分；3D 位姿为何不进基座
  / **Object conformance standard** (`docs/conformance.md`, bilingual): requirements
  R1–R8 with their verification status, the capability/state split, and why 3D
  pose stays out of the base
- **R8 可自述**：物件侧新增 `object_state_t`（位置、姿态四元数、线/角速度）与
  `object_capability_t`（自由度、限位、最大速率、质量），以及
  `object_describe` / `object_capability` / `object_set_state` / `object_state`；
  `base/verify.c` 增加 6 项断言。基座接口不变
  / **R8 self-description**: the object side gains `object_state_t` and
  `object_capability_t` plus four accessors; `base/verify.c` adds 6 assertions.
  The base interface is unchanged
- **参照系由物件自己解（设计决定 15，方案 A）**：新增 `object_resolve()`，沿参照链
  直读参照系物件的运动，物件之间直连、不经过基座；成环与断链由物件侧拒绝。
  `base/verify.c` 增加 6 项断言。参考实现只做平移合成，尚不按参照系姿态旋转
  / **Objects resolve their own frame (decision 15, option A)**: new
  `object_resolve()` walks the frame chain reading each frame object's motion
  directly, object to object, never through the base; cycles and broken chains
  are rejected on the object side. `base/verify.c` adds 6 assertions. The
  reference only composes translation and does not yet rotate by orientation
- **执行模型（设计决定 16）**：新增 `object_run(now_ns)` 与 `object_step_count()`，
  按各物件到达时申报的 `period_ns` 推进其运动环，把解算出的运动积分进位置；
  时间由调用者给出，基座不调度、不计时。`base/verify.c` 增加 6 项断言（合成时钟）
  / **Execution model (decision 16)**: new `object_run(now_ns)` and
  `object_step_count()` advance each object's motion loop at the `period_ns` it
  declared on arrival, integrating resolved motion into position; time is
  supplied by the caller and the base neither schedules nor keeps time.
  `base/verify.c` adds 6 assertions (synthetic clock)
- **执行层接入真实时钟**：PIT 100 Hz 节拍在 `kmain.c` 主循环中驱动 `object_run`，
  中断处理只累加节拍；启动后物件随真实时间持续运动，内核不再停在 `[idle] halting`
  / **Execution layer on a real clock**: 100 Hz PIT ticks drive `object_run` from
  the main loop in `kmain.c`, while the interrupt handler only counts ticks;
  objects now keep moving in real time and the kernel no longer stops at
  `[idle] halting`
- **运行时热插拔**：新增 `pci_poll()`，主循环每 100 ms 重扫 PCI 总线并与上次
  结果比对，新设备到达（`object_plug`）、消失设备离开（`object_unplug`）；
  拔出请求通过 QEMU PIIX4 ACPI 热插拔寄存器（0xAE00）完成弹出。
  新增 `tools/hotplug-test.sh`，运行中插入并拔出 e1000 网卡验证
  / **Runtime hot-plug**: new `pci_poll()` rescans the PCI bus every 100 ms from
  the main loop and diffs against the previous scan — new devices arrive, vanished
  ones depart; removal requests are completed through the QEMU PIIX4 ACPI hotplug
  registers (0xAE00). New `tools/hotplug-test.sh` adds and removes an e1000 NIC
  while the kernel runs
- **第二个处理器架构 riscv64**（`make ARCH=riscv64`，QEMU virt + OpenSBI）：
  新增 `arch/riscv64/`（入口、链接脚本、16550 串口、time CSR 驱动执行层）。
  `base/` 未改一行，全部验证在 riscv64 上通过；Makefile 的架构相关选项集中到一处
  / **Second processor architecture, riscv64** (`make ARCH=riscv64`, QEMU virt +
  OpenSBI): new `arch/riscv64/` (entry, linker script, 16550 UART, time CSR
  driving the execution layer). `base/` is unchanged and all verification passes
  on riscv64; architecture-specific Makefile options are gathered in one place
- **参照系姿态旋转**：`object_resolve()` 每升一级先按参照系的姿态四元数旋转运动
  （线 0..2、角 3..5），再叠加参照系自身的运动；定点乘法用 128 位中间积。
  `base/verify.c` 增加 4 项断言（不转、转 180°、转 90°、相对旋转参照系静止），
  x86_64 与 riscv64 均通过
  / **Frame orientation**: at each level `object_resolve()` first rotates the
  motion (linear 0..2, angular 3..5) by the frame's orientation quaternion, then
  adds the frame's own motion; fixed-point multiplication uses a 128-bit
  intermediate. `base/verify.c` adds 4 assertions, passing on x86_64 and riscv64
- **符合性标准 R1–R3 自动检验**：`base/verify.c` 增加 6 项断言（零运动即静止、
  事件到期后继续运动、申报属性可读且离开后失效）；新增 `object_declared()`，
  物件侧保存到达时申报的 `unit` / `period_ns` 供大脑直读。R1–R8 现均已检验或由类型保证
  / **Automated R1–R3 conformance checks**: `base/verify.c` adds 6 assertions
  (zero motion means still, motion continues after the event expires, declared
  properties are readable and gone after departure); new `object_declared()`
  keeps the arrival-time `unit` / `period_ns` on the object side for the brain.
  R1–R8 are now all tested or type-enforced
- **riscv64 总线发现**：PCI 驱动移到两种架构共用的 `drivers/pci.c`；配置空间访问与
  热插拔弹出改由架构层的 `arch_pci_read32()` / `arch_pci_eject_pending()` 提供
  （x86_64 端口 I/O，riscv64 ECAM 0x30000000）。QEMU virt 上发现主桥、e1000、virtio-net
  / **riscv64 bus discovery**: the PCI driver moves to `drivers/pci.c`, shared by both
  architectures; configuration-space access and hotplug eject are supplied by the
  architecture layer through `arch_pci_read32()` / `arch_pci_eject_pending()`
  (x86_64 port I/O, riscv64 ECAM at 0x30000000). On QEMU virt it finds the host
  bridge, an e1000 and a virtio-net device
- **riscv64 定时器中断**：新增 `arch/riscv64/trap.c` 与 `traps.S`（`stvec` 直接模式，
  保存全部寄存器后调用 `trap_dispatch`）。定时器经 SBI TIME 扩展（EID 0x54494D45）
  编程 —— OpenSBI 用 PMP 把 CLINT（0x02000000）设为 S 态无访问权限，直读写分别得到
  scause 5 与 scause 7，实测 pmpcfg0 确认。主循环 `wfi` 等中断；迟到运行按
  设计决定 16 只推进一次、不补跑，因此节拍与步数可能相差一小步，串口会同时
  打印二者并说明原因
  / **riscv64 timer interrupts**: new `arch/riscv64/trap.c` and `traps.S` (`stvec`
  in direct mode; all registers are saved before calling `trap_dispatch`). The timer
  is programmed through the SBI TIME extension (EID 0x54494D45) — OpenSBI marks the
  CLINT (0x02000000) as S-mode no-access through PMP, so a direct read or write
  raises scause 5 or scause 7 respectively, confirmed by reading pmpcfg0. The main
  loop waits in `wfi`; under decision 16 a late run steps once rather than catching
  up, so ticks and steps may differ slightly and both are printed

- **安全、可靠性与性能评估**：新增目标内核基准与压力测试，覆盖合法/拒绝路径、
  1 层与 8 层参照链、全部可用槽位的最坏推进、表满故障关闭、伪造句柄拒绝和
  20,000 次插拔循环；新增 `tools/bench.sh` 与中英文评估报告。QEMU 实测最坏推进
  约占一个 100 Hz 节拍的 1% 至 2%（**该数字已被后续尾延迟门禁取代**：
  同一负载现按 p99.9 / 最大值报告，见本文上方「可重复的尾延迟门禁」）
  / **Security, reliability, and performance assessment**: new in-kernel benchmarks
  and stress tests cover accepted/rejected paths, one- and eight-object frame chains,
  a worst pass over every available slot, fail-closed capacity exhaustion, forged
  handles, and 20,000 plug/unplug cycles. `tools/bench.sh` and bilingual assessment
  reports reproduce the results; the measured worst pass consumes about 1% to 2% of
  a 100 Hz tick under QEMU (**superseded by the tail-latency gate below**: the same
  workload is now reported as p99.9 / maximum)
- **保护状态自报**：x86_64 打印 CR0/CR4/CR3 与页目录权限；riscv64 打印 satp。
  当前证据明确显示 x86_64 为可写可执行恒等映射且 `CR0.WP=0`，riscv64 为 Bare
  模式，因此尚无生产级内存或上层大脑隔离
  / **Protection-state self-reporting**: x86_64 prints CR0/CR4/CR3 and page-directory
  permissions, while riscv64 prints satp. The evidence shows writable/executable
  identity mappings with `CR0.WP=0` on x86_64 and Bare mode on riscv64, so production
  memory isolation and upper-brain sandboxing are not yet present

### Changed / 变更

- **基座不再接收任何自述属性（设计决定 17）**：删除 `wire_desc_t`，`base_arrive()`
  改为无参数；接线表每槽只剩世代号与在用标记。`unit` / `period_ns` 只保存在物件侧，
  大脑经 `object_declared()` 直读。`object_plug()` 签名不变
  / **The base no longer receives any self-declared properties (decision 17)**:
  `wire_desc_t` is removed and `base_arrive()` takes no arguments; each wiring-table
  slot holds only a generation and an in-use flag. `unit` / `period_ns` live only on
  the object side, read by the brain through `object_declared()`. `object_plug()`
  keeps its signature
- **确立统一模型：一切皆是运动物件**。大脑不再是一个独立类别，而是「恰好正在
  驱动基座」的普通接线 —— 没有「大脑槽」，换大脑与物件热插拔是同一个机制，
  基座对称且不授权；**基座是唯一的非物件**（纯函数）
  / **Unified model established: everything is a motion object.** A brain is no
  longer a separate category but simply the ordinary wire that happens to be
  driving the base — there is no "brain slot", replacing a brain is the same
  mechanism as object hot-plug, and the base is symmetric and grants no
  authority; **the base is the only non-object** (a pure function)
- `base_attach` → `base_arrive`，`base_detach` → `base_depart`：
  接线不再由代码「接入」，而是由总线驱动上报「到达」——明确了接线
  来自发现事件，是唯一来源
  / `base_attach` → `base_arrive` and `base_detach` → `base_depart`: wiring is
  no longer "attached" by code but reported as an arrival by a bus driver —
  making discovery the single source of wiring
- 设计模型从「进程/文件」式内核彻底转向「一切皆运动」基座模型
  / The design model moved completely from a process/file-style kernel to the "everything is motion" base model
- 基座定位重新确立为**无状态**：不保存世界信息，只持有接线
  / The base is re-established as **stateless**: it stores no world information, only wiring

### Fixed / 修复

- **统一模型自检遗留三个物件**：`brain2`、`hand`、`foot` 在测试结束后未归还，
  会静默减少后续可用容量。现自检结束时全部拔出，基准入口容量只反映真实 PCI
  设备占用
  / **The unified-model self-test leaked three objects**: `brain2`, `hand`, and
  `foot` remained plugged after the test, silently reducing later capacity. They are
  now released, so benchmark entry capacity reflects only real PCI devices
- **接线句柄复用会让死句柄复活**。此前 `wire_t` 就是槽位下标，旧大脑
  离开后新物件立刻复用同一槽位，于是「已离开的句柄」重新变得有效，
  旧大脑会对着陌生物件下指令。在热插拔系统里这是事故级缺陷。
  现句柄编码为 `(世代号 << 16) | 槽位`，世代单调递增，离开的句柄
  永远只是个死句柄，不会再指向任何东西。
  / **Wire handle reuse resurrected dead handles.** `wire_t` used to be a slot
  index, so a departed brain's slot was immediately reused and the "dead"
  handle became valid again — the old brain would then command a stranger. In
  a hot-plug system that is an accident-class defect. Handles now encode
  `(generation << 16) | slot` with a monotonic generation, so a departed
  handle stays dead forever.

- **引导入口必为 32 位代码**。`XEN_ELFNOTE_PHYS32_ENTRY` 的 `PHYS32`
  即「32 位入口」，QEMU 进入时 CPU 处于 32 位保护模式。此前入口按
  64 位编写，`REX` 前缀被当成 `dec`，`lea` 退化为「取位移」，导致
  `rsp`/`cr3` 指向错误地址、内核在 `base_init` 处静默停住。
  现改为 32 位 stub 完成 PAE → CR3 → LME → PG → 远跳转的切换。
  / **The boot entry must be 32-bit code.** `PHYS32` in
  `XEN_ELFNOTE_PHYS32_ENTRY` means a 32-bit entry point; QEMU enters in
  32-bit protected mode. The entry was previously written as 64-bit
  code, so `REX` prefixes were decoded as `dec` and `lea` degenerated
  into "take the displacement", leaving `rsp`/`cr3` pointing at the
  wrong addresses and the kernel silently stalling in `base_init`. It
  is now a 32-bit stub doing PAE → CR3 → LME → PG → far jump.
- **可写段必须文件承载**。纯 `NOBITS` 的 `.bss` 自成一 ELF 段时
  `FileSiz = 0`，QEMU 的 PVH 加载器不会映射它，写它直接页错误。
  现把 `.bss` 与栈并入文件承载的 `.data` 段。
  / **The writable segment must be file-backed.** A purely `NOBITS`
  `.bss` forming its own ELF segment has `FileSiz = 0`; QEMU's PVH
  loader never maps it, so writing to it faults. `.bss` and the stack
  are now folded into the file-backed `.data` segment.
- **栈不得与数据同址**。此前栈顶与接线表起点重合，`base_init` 的返回
  地址入栈即被清零。现栈排在可写段最末尾、`__bss_end` 之后。
  / **The stack must not share memory with data.** The top of the stack
  used to coincide with the start of the wire table, so `base_init`'s
  return address was zeroed as soon as it was pushed. The stack now
  sits at the very end of the writable segment, after `__bss_end`.

### Removed / 移除

- 命令态 / 自报态双表模型（与无状态基座冲突）/ Dual-table model (conflicts with the stateless base)
- 时间轮记账与「到点置静止」/ Time-wheel ledger and "set to still at expiry"
- 运动学拓扑、双重 deadline、故障检测（均属大脑职责）
  / Kinematic topology, dual deadlines, fault detection (all belong to the brain)
- 旧的内核骨架（`kernel/core/sched.c`、`ipc.c`、`cap.c`）标记为废弃
  / Legacy kernel skeleton marked deprecated

### Deprecated / 废弃

- `kernel/include/hal.h`、`cap.h`、`ipc.h`、`mm.h`、`sched.h` — 沿用通用微内核假设，待重写
  / Based on generic microkernel assumptions; to be rewritten

---

## 版本号规则 / Versioning

| 版本 / Version | 含义 / Meaning |
|---|---|
| `0.x` | 设计阶段，接口不稳定 / Design stage, unstable interface |
| `1.0.0` | 基座语义冻结、首个可运行目标 / Base semantics frozen, first runnable target |

