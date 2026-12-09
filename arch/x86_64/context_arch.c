/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * context_arch.c — x86_64 上下文初始帧构造
 *
 * 与 context.asm 的寄存器布局约定一致：
 *   slot[0..5] = rbx,rbp,r12,r13,r14,r15；sp；rip
 * 首次切入：rip = trampoline，r12 = entry，r13 = arg。
 * switch_regs 做 jmp（不是 call），所以栈顶不需要返回地址；
 * 只需保证 call entry 前 rsp % 16 == 0（SysV ABI）。
 */
#include "../../kernel/include/context.h"
#include <stdint.h>

extern void kernel_ctx_entry_trampoline(void);

void kernel_ctx_arch_init(kernel_context_t *c)
{
        /*
         * 栈向低地址增长。stack_base 是最低地址，栈顶 = base + size。
         * 向下对齐到 16，保证 call entry 前满足 SysV 栈对齐。
         */
        uint64_t top = ((uint64_t)(uintptr_t)c->stack_base + c->stack_size) & ~15ULL;

        for (unsigned i = 0; i < 13; i++)
                c->regs.slot[i] = 0;
        c->regs.slot[2] = (uint64_t)(uintptr_t)c->entry;   /* r12 */
        c->regs.slot[3] = (uint64_t)(uintptr_t)c->arg;     /* r13 */
        c->regs.sp  = top;
        c->regs.rip = (uint64_t)(uintptr_t)kernel_ctx_entry_trampoline;
}
