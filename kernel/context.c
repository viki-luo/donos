/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/context.c — 执行上下文表与切换逻辑（架构无关部分）
 *
 * 寄存器保存/恢复的汇编原语由 arch/<arch>/context.S 提供：
 *   kernel_ctx_switch_regs(save, restore)  保存当前到 save，从 restore 恢复
 *
 * 退出路径只改上下文表，不触碰 base/ 或 object 表（契约 §5 C-01）。
 */
#include "context.h"

static kernel_context_t table[KERNEL_CONTEXT_MAX];
static kernel_context_t *current;
static kernel_context_t boot_ctx;    /* 引导上下文（主循环），id=0 */
static bool initialised;

/* 架构原语：保存当前 callee-saved 到 save，从 restore 恢复并跳转。 */
void kernel_ctx_switch_regs(kernel_ctx_regs_t *save,
                            const kernel_ctx_regs_t *restore);

void kernel_ctx_init(void)
{
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                table[i].state = KERNEL_CTX_FREE;
                table[i].generation = 0;
                table[i].id = 0;
        }
        boot_ctx.state = KERNEL_CTX_RUNNING;
        boot_ctx.id = 0;
        boot_ctx.generation = 0;
        current = &boot_ctx;
        initialised = true;
}

kernel_ctx_t kernel_ctx_current(void)
{
        return current->id;
}

static kernel_context_t *lookup(kernel_ctx_t ctx)
{
        if (ctx == 0)
                return &boot_ctx;
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++)
                if (table[i].id == ctx)
                        return &table[i];
        return 0;
}

bool kernel_ctx_alive(kernel_ctx_t ctx)
{
        kernel_context_t *c = lookup(ctx);
        return c && (c->state == KERNEL_CTX_READY ||
                     c->state == KERNEL_CTX_RUNNING);
}

bool kernel_ctx_exit_status(kernel_ctx_t ctx, int *status)
{
        kernel_context_t *c = lookup(ctx);
        if (!c || c->state != KERNEL_CTX_EXITED)
                return false;
        if (status)
                *status = c->exit_status;
        return true;
}

kernel_ctx_t kernel_ctx_create(kernel_ctx_entry_t entry, void *arg,
                               void *stack_base, uint64_t stack_size)
{
        if (!initialised || !entry || !stack_base ||
            stack_size < 256 || (stack_size & 15u))
                return 0;

        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *c = &table[i];
                if (c->state != KERNEL_CTX_FREE && c->state != KERNEL_CTX_EXITED)
                        continue;
                if (c->generation == UINT64_MAX) {
                        c->state = KERNEL_CTX_RETIRED;
                        continue;
                }
                c->generation += 1;
                c->id = c->generation;
                c->entry = entry;
                c->arg = arg;
                c->exit_status = 0;
                c->stack_base = stack_base;
                c->stack_size = stack_size;
                /* 架构层构造初始帧：对齐栈顶，设置入口。 */
                extern void kernel_ctx_arch_init(kernel_context_t *c);
                kernel_ctx_arch_init(c);
                c->state = KERNEL_CTX_READY;
                return c->id;
        }
        return 0;
}

bool kernel_ctx_switch(kernel_ctx_t ctx)
{
        kernel_context_t *next = lookup(ctx);
        if (!next || (next->state != KERNEL_CTX_READY &&
                      next->state != KERNEL_CTX_RUNNING))
                return false;

        kernel_context_t *prev = current;
        if (prev == next)
                return true;

        current = next;
        next->state = KERNEL_CTX_RUNNING;
        kernel_ctx_switch_regs(&prev->regs, &next->regs);
        return true;
}

void kernel_ctx_exit(int status)
{
        kernel_context_t *me = current;
        me->exit_status = status;
        me->state = KERNEL_CTX_EXITED;
        current = &boot_ctx;
        /* 切回引导上下文；boot 的 regs 由上次 switch 保存。 */
        kernel_ctx_switch_regs(&me->regs, &boot_ctx.regs);
        for (;;)
                ;  /* 不可达：切回后不再恢复到已退出上下文 */
}
