/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * traps.S — riscv64 陷阱入口（含 C-02 用户态陷入）
 *
 * stvec 直接模式：所有陷阱跳到 trap_entry。
 *
 * C-02 栈切换：sscratch 保存当前用户上下文的内核栈顶；内核上下文为 0。
 * 进入时 csrrw sp, sscratch, sp：
 *   来自 U 态：sscratch = 内核栈顶 → sp = 内核栈顶，sscratch = 用户 sp。
 *   来自 S 态：sscratch = 0 → sp = 0，sscratch = 原内核 sp；随后 csrr sp 恢复。
 * 原始 sp 保存到帧的 offset 240；恢复时最后一条从帧 ld sp，再 sret。
 * 返回前由 arch_set_trap_stack()（C）按当前上下文重设 sscratch。
 *
 * 帧布局：x1 与 x3..x31 各 8 字节（offset 0..232），原 sp 在 offset 240。
 */
        .section .text
        .p2align 2
        .globl  trap_entry
trap_entry:
        csrrw   sp, sscratch, sp        /* 交换 sp 与 sscratch */
        bnez    sp, 1f                  /* sp != 0 → 来自 U 态，已是内核栈 */
        csrr    sp, sscratch            /* 来自 S 态：sscratch = 原内核 sp */
1:
        addi    sp, sp, -256

        sd      x1,    0(sp)
        sd      x3,    8(sp)
        sd      x4,   16(sp)
        sd      x5,   24(sp)
        sd      x6,   32(sp)
        sd      x7,   40(sp)
        sd      x8,   48(sp)
        sd      x9,   56(sp)
        sd      x10,  64(sp)
        sd      x11,  72(sp)
        sd      x12,  80(sp)
        sd      x13,  88(sp)
        sd      x14,  96(sp)
        sd      x15, 104(sp)
        sd      x16, 112(sp)
        sd      x17, 120(sp)
        sd      x18, 128(sp)
        sd      x19, 136(sp)
        sd      x20, 144(sp)
        sd      x21, 152(sp)
        sd      x22, 160(sp)
        sd      x23, 168(sp)
        sd      x24, 176(sp)
        sd      x25, 184(sp)
        sd      x26, 192(sp)
        sd      x27, 200(sp)
        sd      x28, 208(sp)
        sd      x29, 216(sp)
        sd      x30, 224(sp)
        sd      x31, 232(sp)

        /* 保存原始 sp（用户 sp 或内核 sp）到 offset 240。x5 原值已在帧里。 */
        csrr    x5, sscratch
        sd      x5, 240(sp)

        /*
         * R1（K-02）：把 sscratch 置为「已在内核栈上」哨兵（0）。
         *
         * 嵌套陷阱的判定靠它：若处理期间再来一次陷入，入口处
         * csrrw sp, sscratch, sp 会得到 sp=0、sscratch=当前内核 sp，
         * 于是 bnez 不成立、从 sscratch 取回当前 sp —— 内层帧落在
         * 外层帧下方，不覆盖外层现场。反之，若 sscratch 仍保留着
         * 「被中断者的原始 sp」，内层会跳到那个地址重建帧，
         * 直接覆盖正在使用的外层帧。
         *
         * 现状补充：RISC-V 陷入时硬件会清 sstatus.SIE，处理期间
         * 不会有定时器中断插入，因此嵌套当前不可达；哨兵是让协议
         * 本身正确，而不是修一个正在发生的崩溃。返回前
         * arch_set_trap_stack() 会为「即将恢复的上下文」重设 sscratch。
         */
        csrw    sscratch, zero

        csrr    a0, scause
        csrr    a1, sepc
        csrr    a2, stval
        mv      a3, sp                  /* frame：保存的寄存器，供 ecall 派发 */
        call    trap_dispatch
        csrw    sepc, a0                /* trap_dispatch 返回恢复地址 */
        call    arch_set_trap_stack     /* 按当前上下文重设 sscratch */

        ld      x1,    0(sp)
        ld      x3,    8(sp)
        ld      x4,   16(sp)
        ld      x5,   24(sp)
        ld      x6,   32(sp)
        ld      x7,   40(sp)
        ld      x8,   48(sp)
        ld      x9,   56(sp)
        ld      x10,  64(sp)
        ld      x11,  72(sp)
        ld      x12,  80(sp)
        ld      x13,  88(sp)
        ld      x14,  96(sp)
        ld      x15, 104(sp)
        ld      x16, 112(sp)
        ld      x17, 120(sp)
        ld      x18, 128(sp)
        ld      x19, 136(sp)
        ld      x20, 144(sp)
        ld      x21, 152(sp)
        ld      x22, 160(sp)
        ld      x23, 168(sp)
        ld      x24, 176(sp)
        ld      x25, 184(sp)
        ld      x26, 192(sp)
        ld      x27, 200(sp)
        ld      x28, 208(sp)
        ld      x29, 216(sp)
        ld      x30, 224(sp)
        ld      x31, 232(sp)

        ld      sp, 240(sp)             /* 最后恢复原始 sp，再 sret */
        sret
