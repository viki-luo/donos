/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * syscall_arch.c — x86_64 int 0x80 帧提取与写回
 *
 * isr.asm 的 isr_common 压栈顺序（栈向下增长，先 push 地址最高）：
 *   push rax  → 基址+72   push rcx → +64   push rdx → +56
 *   push rsi  → +48       push rdi → +40   push r8  → +32
 *   push r9   → +24       push r10 → +16   push r11 → +8
 *   push r12  → +0        （C 侧拿到 r12 的地址作为基址）
 *   +80 向量  +88 错误码  +96 rip …
 *
 * ABI（docs/syscall-abi.md §1）：
 *   调用号 RAX；参数 RDI,RSI,RDX,RCX,R8,R9；返回值写回 RAX。
 *   保留寄存器：除 RAX 外全部 GPR —— 本函数只写基址+72。
 */
#include "../../kernel/include/syscall.h"
#include "../../kernel/include/context.h"
#include <stdint.h>
#include <stdbool.h>

/* 由 kernel/syscall.c 提供。 */
int64_t kernel_syscall_dispatch(uint64_t nr, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6);
bool kernel_ctx_wait_park(void *frame);

/* 由 kernel/context.c 提供：sys_yield 的让出路径（不返回到本调用帧）。 */
void kernel_ctx_yield(void *frame);

/* 由 isr.asm 的 syscall_path 调用；base 指向保存的 r12（最低地址）。 */
void syscall_dispatch(uint64_t *base)
{
        uint64_t nr = base[9];    /* RAX: +72 */
        uint64_t a1 = base[5];    /* RDI: +40 */
        uint64_t a2 = base[6];    /* RSI: +48 */
        uint64_t a3 = base[7];    /* RDX: +56 */
        uint64_t a4 = base[8];    /* RCX: +64 */
        uint64_t a5 = base[4];    /* R8:  +32 */
        uint64_t a6 = base[3];    /* R9:  +24 */

        int64_t ret = kernel_syscall_dispatch(nr, a1, a2, a3, a4, a5, a6);

        if (ret == DONOS_E_BLOCKED) {
                if (kernel_ctx_wait_park(base))
                        return;
                ret = DONOS_E_INVAL;
        }

        /* 只写返回寄存器；其他 GPR 由 isr_common 原样弹回。 */
        base[9] = (uint64_t)ret;

        /*
         * P2-2：sys_yield 不返回用户态——写回 a0=0 后按完整现场
         * 保存并切回引导上下文；恢复时 iretq 从 int 0x80 的下一条
         * 指令继续，RAX 已是 0。
         */
        if (nr == DONOS_SYS_YIELD)
                kernel_ctx_yield(base);
}
