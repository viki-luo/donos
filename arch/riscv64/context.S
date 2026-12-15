/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * context.S — riscv64 执行上下文保存/恢复原语
 *
 * kernel_ctx_switch_regs(save, restore)
 *   a0 = save    (kernel_ctx_regs_t*)       保存当前 callee-saved + sp + ra
 *   a1 = restore (const kernel_ctx_regs_t*) 恢复并跳转到 restore->rip
 *
 * kernel_ctx_regs_t 布局（8 字节步长，与 x86_64 同结构体）：
 *   slot[0]  = ra      → +0
 *   slot[1..12] = s0..s11 → +8..+96
 *   sp → +104    rip → +112
 * 首次切入：rip = trampoline，s0 = entry，s1 = arg。
 */
        .section .text
        .p2align 2
        .globl  kernel_ctx_switch_regs
kernel_ctx_switch_regs:
        /* 保存当前 ra 与 s0..s11 */
        sd      ra,   0(a0)
        sd      s0,   8(a0)
        sd      s1,  16(a0)
        sd      s2,  24(a0)
        sd      s3,  32(a0)
        sd      s4,  40(a0)
        sd      s5,  48(a0)
        sd      s6,  56(a0)
        sd      s7,  64(a0)
        sd      s8,  72(a0)
        sd      s9,  80(a0)
        sd      s10, 88(a0)
        sd      s11, 96(a0)
        sd      sp, 104(a0)
        sd      ra, 112(a0)         /* 返回点 = 本函数的 ra */

        /* 恢复目标 */
        ld      ra, 112(a1)
        ld      sp, 104(a1)
        ld      s0,   8(a1)
        ld      s1,  16(a1)
        ld      s2,  24(a1)
        ld      s3,  32(a1)
        ld      s4,  40(a1)
        ld      s5,  48(a1)
        ld      s6,  56(a1)
        ld      s7,  64(a1)
        ld      s8,  72(a1)
        ld      s9,  80(a1)
        ld      s10, 88(a1)
        ld      s11, 96(a1)
        jr      ra

        .globl  kernel_ctx_entry_trampoline
kernel_ctx_entry_trampoline:
        /* s0 = entry，s1 = arg；arch_init 已把 sp 对齐到 16。 */
        mv      a0, s1
        jalr    s0
        /* entry 返回 = 隐式 exit(0) */
        li      a0, 0
        call    kernel_ctx_exit
1:      j       1b

        /*
         * 用户上下文首次切入：sret 进入 U 态。
         * s0 = user_rip，s1 = user_rsp。sepc = user_rip，
         * sstatus.SPP = 0（U 态）、SPIE = 1（sret 后开中断）。
         */
        .globl  user_enter_trampoline
user_enter_trampoline:
        csrw    sepc, s0
        csrr    t0, sstatus
        li      t1, 0x100               /* SPP = bit 8 */
        not     t1, t1
        and     t0, t0, t1              /* 清 SPP → 返回 U 态 */
        li      t1, 0x20                /* SPIE = bit 5 */
        or      t0, t0, t1              /* 置 SPIE → sret 后开中断 */
        csrw    sstatus, t0
        mv      sp, s1                  /* 用户栈顶 */

        /*
         * R1（K-04）：清零用户态可见的全部寄存器。
         * s0 的使命（user_rip）已写入 sepc，s1 的使命（user_rsp）
         * 已移入 sp，两者此刻都可以覆盖。t0 先归零，再作为源
         * 广播到其余寄存器 —— addi rd, zero, 0 不依赖任何寄存器。
         */
        addi    t0, zero, 0
        mv      a0, t0
        mv      a1, t0
        mv      a2, t0
        mv      a3, t0
        mv      a4, t0
        mv      a5, t0
        mv      a6, t0
        mv      a7, t0
        mv      t1, t0
        mv      t2, t0
        mv      t3, t0
        mv      t4, t0
        mv      t5, t0
        mv      t6, t0
        mv      ra, t0
        mv      s0, t0
        mv      s1, t0
        mv      s2, t0
        mv      s3, t0
        mv      s4, t0
        mv      s5, t0
        mv      s6, t0
        mv      s7, t0
        mv      s8, t0
        mv      s9, t0
        mv      s10, t0
        mv      s11, t0
        sret

        /*
         * R2：arch_user_resume(save, preempt)
         * 保存当前内核返回点，再恢复完整用户陷入帧。
         */
        .globl  arch_user_resume
arch_user_resume:
        sd      ra,   0(a0)
        sd      s0,   8(a0)
        sd      s1,  16(a0)
        sd      s2,  24(a0)
        sd      s3,  32(a0)
        sd      s4,  40(a0)
        sd      s5,  48(a0)
        sd      s6,  56(a0)
        sd      s7,  64(a0)
        sd      s8,  72(a0)
        sd      s9,  80(a0)
        sd      s10, 88(a0)
        sd      s11, 96(a0)
        sd      sp, 104(a0)
        sd      ra, 112(a0)

        ld      t0, 248(a1)             /* sepc */
        csrw    sepc, t0
        ld      t0, 256(a1)             /* sstatus */
        csrw    sstatus, t0

        ld      x1,    0(a1)
        ld      x3,    8(a1)
        ld      x4,   16(a1)
        ld      x6,   32(a1)
        ld      x7,   40(a1)
        ld      x8,   48(a1)
        ld      x9,   56(a1)
        ld      x10,  64(a1)
        ld      x12,  80(a1)
        ld      x13,  88(a1)
        ld      x14,  96(a1)
        ld      x15, 104(a1)
        ld      x16, 112(a1)
        ld      x17, 120(a1)
        ld      x18, 128(a1)
        ld      x19, 136(a1)
        ld      x20, 144(a1)
        ld      x21, 152(a1)
        ld      x22, 160(a1)
        ld      x23, 168(a1)
        ld      x24, 176(a1)
        ld      x25, 184(a1)
        ld      x26, 192(a1)
        ld      x27, 200(a1)
        ld      x28, 208(a1)
        ld      x29, 216(a1)
        ld      x30, 224(a1)
        ld      x31, 232(a1)
        ld      sp, 240(a1)
        ld      t0, 24(a1)
        ld      a1, 72(a1)
        sret
