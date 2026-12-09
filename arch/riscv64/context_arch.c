/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * context_arch.c — riscv64 上下文初始帧构造
 *
 * 与 context.S 的寄存器布局约定一致：
 *   slot[0] = ra；slot[1..12] = s0..s11；sp；rip
 * 首次切入：rip = trampoline，s0 = entry，s1 = arg。
 * trampoline 用 jalr 进入 entry，因此 ra 必须指向一个不会返回的着陆点；
 * entry 返回时落到 kernel_ctx_exit。
 */
#include "../../kernel/include/context.h"
#include <stdint.h>

extern void kernel_ctx_entry_trampoline(void);

void kernel_ctx_arch_init(kernel_context_t *c)
{
        uint64_t top = ((uint64_t)(uintptr_t)c->stack_base + c->stack_size) & ~15ULL;

        for (unsigned i = 0; i < 13; i++)
                c->regs.slot[i] = 0;
        c->regs.slot[1] = (uint64_t)(uintptr_t)c->entry;   /* s0 */
        c->regs.slot[2] = (uint64_t)(uintptr_t)c->arg;     /* s1 */
        c->regs.sp  = top;
        c->regs.rip = (uint64_t)(uintptr_t)kernel_ctx_entry_trampoline;
}
