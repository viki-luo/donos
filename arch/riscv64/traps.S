/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * traps.S — riscv64 陷阱入口（含 C-02 用户态陷入）
 *
 * stvec 直接模式：所有陷阱跳到 trap_entry。
 *
 * R2 陷入栈：sscratch 恒指专用陷入栈顶（见 user.c::arch_set_trap_stack）。
 * 进入时 csrrw sp, sscratch, sp：sp ← 陷入栈顶，sscratch ← 被陷入者的
 * 原 sp（用户 sp 或内核 sp），保存在帧尾 offset 240；sret 前最后一条
 * ld sp 恢复。任何陷入都绝不压在上下文调用栈上 —— 否则深陷入帧会
 * 踩坏 boot_ctx.regs 保存的可恢复续点帧（实测无声挂死的根因）。
 *
 * 处理期间硬件清 SIE，不会嵌套，故无需嵌套判定；返回前由
 * arch_set_trap_stack()（C）重设 sscratch = 陷入栈顶。
 *
 * 帧布局：x1 与 x3..x31 各 8 字节（offset 0..232），原 sp 在 offset 240。
 */
        .section .text
        .p2align 2
        .globl  trap_entry
trap_entry:
        csrrw   sp, sscratch, sp        /* sp ← 陷入栈顶；sscratch ← 原 sp */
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
         * R2：专用陷入栈下无需 K-02 哨兵。处理期间硬件清 SIE，
         * 不会嵌套；若未来引入嵌套，需先扩展本协议（当前 sscratch
         * 保存着被陷入者的原 sp，内层 csrrw 会以它重建帧）。
         * 返回前 arch_set_trap_stack() 重设 sscratch = 陷入栈顶。
         */

        csrr    a0, scause
        csrr    a1, sepc
        csrr    a2, stval
        mv      a3, sp                  /* frame：保存的寄存器，供 ecall 派发 */
        call    trap_dispatch
        csrw    sepc, a0                /* trap_dispatch 返回恢复地址 */
        call    arch_set_trap_stack     /* sscratch = 专用陷入栈顶 */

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
