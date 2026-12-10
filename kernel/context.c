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

#include <stddef.h>

static kernel_context_t table[KERNEL_CONTEXT_MAX];
static kernel_context_t *current;
static kernel_context_t boot_ctx;    /* 引导上下文（主循环），id=0 */
static bool initialised;

/*
 * 全局单调句柄计数器，从 1 起。按槽位各自计数会让同时存活的上下文
 * 拿到相同句柄（lookup 只能命中第一个）——句柄必须全局唯一且不复用。
 * 计数到 UINT64_MAX 后所有槽位退休（create 返回 false），永不回绕。
 */
static uint64_t next_id;

/* 架构原语：保存当前 callee-saved 到 save，从 restore 恢复并跳转。 */
void kernel_ctx_switch_regs(kernel_ctx_regs_t *save,
                            const kernel_ctx_regs_t *restore);

void kernel_ctx_init(void)
{
        /* 重复初始化会清空正在运行的上下文状态，拒绝第二次调用。 */
        if (initialised)
                return;
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                table[i].state = KERNEL_CTX_FREE;
                table[i].generation = 0;
                table[i].id = 0;
                table[i].stack_base = NULL;
                table[i].stack_size = 0;
        }
        next_id = 1;
        boot_ctx.state = KERNEL_CTX_RUNNING;
        boot_ctx.id = 0;
        boot_ctx.generation = 0;
        boot_ctx.stack_base = NULL;
        boot_ctx.stack_size = 0;
        current = &boot_ctx;
        initialised = true;
}

kernel_ctx_t kernel_ctx_current(void)
{
        return initialised ? current->id : 0;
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

/*
 * 创建上下文：成功返回非零句柄，失败（表满/参数非法/栈区间
 * 冲突/句柄耗尽）返回 0。
 */
kernel_ctx_t kernel_ctx_create(kernel_ctx_entry_t entry, void *arg,
                               void *stack_base, uint64_t stack_size)
{
        uintptr_t base, end;

        if (!initialised || !entry || !stack_base ||
            stack_size < 256 || (stack_size & 15u))
                return 0;
        /* 栈区间不得回绕绕回低地址 */
        if ((uint64_t)stack_size >
            UINT64_MAX - (uint64_t)(uintptr_t)stack_base)
                return 0;
        base = (uintptr_t)stack_base;
        end = base + (uintptr_t)stack_size;

        /* 拒绝与任何存活上下文的栈区间重叠 */
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *o = &table[i];
                uintptr_t ob, oe;
                if (o->state != KERNEL_CTX_READY &&
                    o->state != KERNEL_CTX_RUNNING)
                        continue;
                ob = (uintptr_t)o->stack_base;
                oe = ob + (uintptr_t)o->stack_size;
                if (base < oe && ob < end)
                        return 0;
        }

        if (next_id == UINT64_MAX)
                return 0;    /* 句柄空间耗尽：不回绕复用 */

        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *c = &table[i];
                if (c->state != KERNEL_CTX_FREE && c->state != KERNEL_CTX_EXITED)
                        continue;
                c->generation = next_id;
                c->id = next_id;
                next_id += 1;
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

        if (prev && prev != &boot_ctx && prev->state == KERNEL_CTX_RUNNING)
                prev->state = KERNEL_CTX_READY;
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
        /* 引导上下文退出无归处：拒绝并停机，不恢复未保存的 boot 帧。 */
        if (me == &boot_ctx)
                for (;;)
                        ;
        current = &boot_ctx;
        /* 切回引导上下文；boot 的 regs 由上次 switch 保存。 */
        kernel_ctx_switch_regs(&me->regs, &boot_ctx.regs);
        for (;;)
                ;  /* 不可达：切回后不再恢复到已退出上下文 */
}
