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
#include "user.h"
#include "endpoint.h"
#include "time.h"
#include "user_copy.h"

#include <stddef.h>

static kernel_context_t table[KERNEL_CONTEXT_MAX];
static kernel_context_t *current;
static kernel_context_t boot_ctx;    /* 引导上下文（主循环），id=0 */
static bool initialised;

/* 架构钩子（见 kernel/context.c 顶部注释与 arch/<arch>/user.c）：
 *   arch_kernel_paging_root() 返回引导/内核地址空间根（0 表示无独立分页）
 *   arch_ctx_enter(next)      切换到 next 的地址空间并装载陷入栈
 *   arch_user_ctx_setup(c)    为用户上下文构造私有页表并设置 c->paging_root
 */
extern uint64_t arch_kernel_paging_root(void);
extern void arch_ctx_enter(kernel_context_t *next);
extern bool arch_user_ctx_setup(kernel_context_t *c);
extern void arch_user_ctx_free(kernel_context_t *c);
extern void arch_int_set(uint64_t on);
extern uint64_t arch_int_state(void);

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
                table[i].flags = 0;
                table[i].paging_root = 0;
                table[i].user_rip = 0;
                table[i].user_rsp = 0;
                table[i].priv = 0;
                table[i].wait_endpoint = 0;
                table[i].wait_deadline_ns = 0;
                table[i].wait_output_va = 0;
                table[i].wait_output_size = 0;
        }
        next_id = 1;
        boot_ctx.state = KERNEL_CTX_RUNNING;
        boot_ctx.id = 0;
        boot_ctx.generation = 0;
        boot_ctx.stack_base = NULL;
        boot_ctx.stack_size = 0;
        boot_ctx.flags = 0;
        boot_ctx.paging_root = 0;
        boot_ctx.user_rip = 0;
        boot_ctx.user_rsp = 0;
        boot_ctx.priv = 0;
        boot_ctx.wait_endpoint = 0;
        boot_ctx.wait_deadline_ns = 0;
        boot_ctx.wait_output_va = 0;
        boot_ctx.wait_output_size = 0;
        current = &boot_ctx;
        initialised = true;

        /*
         * R1（K-03）：在内核上下文里先把页表根固定下来。懒捕获的旧写法
         * 依赖「之前一定跑过一个内核上下文」这个偶然顺序；一旦启动后
         * 第一个被切入的是用户上下文，缓存里留下的就是用户页表根，
         * 之后再退出用户态也永远回不到内核地址空间。
         */
        (void)arch_kernel_paging_root();
}

kernel_ctx_t kernel_ctx_current(void)
{
        return initialised ? current->id : 0;
}

/* 取一个空闲槽位并分配全局句柄；失败返回 NULL。 */
static kernel_context_t *ctx_take_slot(void)
{
        if (next_id == UINT64_MAX)
                return 0;    /* 句柄空间耗尽：不回绕复用 */
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *c = &table[i];
                if (c->state != KERNEL_CTX_FREE && c->state != KERNEL_CTX_EXITED)
                        continue;
                c->generation = next_id;
                c->id = next_id;
                next_id += 1;
                c->state = KERNEL_CTX_READY;
                c->flags = 0;
                c->paging_root = 0;
                c->user_rip = 0;
                c->user_rsp = 0;
                c->priv = 0;
                c->run_ticks = 0;
                c->wait_endpoint = 0;
                c->wait_deadline_ns = 0;
                c->wait_output_va = 0;
                c->wait_output_size = 0;
                return c;
        }
        return 0;
}

/* 栈区间校验（含回绕）与与存活上下文的重叠检查。 */
static bool stack_range_ok(const void *stack_base, uint64_t stack_size)
{
        uintptr_t base, end;

        if (!stack_base || stack_size < 256 || (stack_size & 15u))
                return false;
        if ((uint64_t)stack_size >
            UINT64_MAX - (uint64_t)(uintptr_t)stack_base)
                return false;
        base = (uintptr_t)stack_base;
        end = base + (uintptr_t)stack_size;
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *o = &table[i];
                uintptr_t ob, oe;
                if (o->state != KERNEL_CTX_READY &&
                    o->state != KERNEL_CTX_RUNNING &&
                    o->state != KERNEL_CTX_WAITING)
                        continue;
                ob = (uintptr_t)o->stack_base;
                oe = ob + (uintptr_t)o->stack_size;
                if (base < oe && ob < end)
                        return false;
        }
        return true;
}

/* 创建上下文：成功返回非零句柄，失败（表满/参数非法/栈区间冲突/句柄耗尽）返回 0。 */
kernel_ctx_t kernel_ctx_create(kernel_ctx_entry_t entry, void *arg,
                               void *stack_base, uint64_t stack_size)
{
        kernel_context_t *c;

        if (!initialised || !entry || !stack_range_ok(stack_base, stack_size))
                return 0;

        c = ctx_take_slot();
        if (!c)
                return 0;

        c->entry = entry;
        c->arg = arg;
        c->exit_status = 0;
        c->stack_base = stack_base;
        c->stack_size = stack_size;
        /* 架构层构造初始帧：对齐栈顶，设置入口。 */
        extern void kernel_ctx_arch_init(kernel_context_t *c);
        kernel_ctx_arch_init(c);
        return c->id;
}

/*
 * 创建用户上下文（C-02）：首次切换进入用户态（x86_64: CPL3 /
 * riscv64: U 态）。kstack 是该上下文的内核栈——陷入/中断时用它。
 * 失败（含页表构造失败）返回 0。
 */
kernel_ctx_t kernel_ctx_create_user(uint64_t user_rip, uint64_t user_rsp,
                                    void *kstack_base, uint64_t kstack_size)
{
        kernel_context_t *c;

        if (!initialised || user_rip == 0 || user_rsp == 0)
                return 0;
        /*
         * R1（K-05）：入口必须落在唯一的用户代码页内，栈必须落在
         * 用户栈页内。只检查「低半规范地址」不够 —— 那会放进
         * 0x0..0x3FFFFF 或 0x402000.. 的地址，而它们在任何用户
         * 页表里都不可映射，切入后第一条指令就页故障，
         * 把一个「本可离线拒绝的参数错误」变成一次受控崩溃。
         * 16 字节对齐：SysV/RISC-V 调用约定都要求入口处栈对齐。
         */
        if (!kernel_user_addr_in_code(user_rip))
                return 0;
        if (!kernel_user_addr_in_stack(user_rsp) || (user_rsp & 15u))
                return 0;
        /* 栈区间不得回绕绕回低地址 */
        if (!kstack_base ||
            (uint64_t)kstack_size >
                UINT64_MAX - (uint64_t)(uintptr_t)kstack_base)
                return 0;
        if (kstack_size < 256 || (kstack_size & 15u))
                return 0;

        /* 与内核栈区间不冲突（用户栈在用户空间，不参与冲突检查） */
        if (!stack_range_ok(kstack_base, kstack_size))
                return 0;

        c = ctx_take_slot();
        if (!c)
                return 0;

        c->entry = 0;
        c->arg = 0;
        c->exit_status = 0;
        c->stack_base = kstack_base;
        c->stack_size = kstack_size;
        c->user_rip = user_rip;
        c->user_rsp = user_rsp;
        if (!arch_user_ctx_setup(c)) {
                c->state = KERNEL_CTX_FREE;
                c->id = 0;
                c->flags = 0;
                return 0;
        }
        c->flags |= KERNEL_CTX_F_USER;
        return c->id;
}

static kernel_context_t *lookup(kernel_ctx_t ctx);

bool kernel_ctx_make_preemptable(kernel_ctx_t ctx)
{
        kernel_context_t *c = lookup(ctx);

        if (!c || c == &boot_ctx || !(c->flags & KERNEL_CTX_F_USER) ||
            (c->state != KERNEL_CTX_READY && c->state != KERNEL_CTX_RUNNING))
                return false;
        c->flags |= KERNEL_CTX_F_PREEMPTABLE;
        return true;
}

bool kernel_ctx_current_is_user(void)
{
        return initialised && current &&
               (current->flags & KERNEL_CTX_F_USER) != 0;
}

kernel_context_t *kernel_ctx_inspect(kernel_ctx_t ctx)
{
        return lookup(ctx);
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
                     c->state == KERNEL_CTX_RUNNING ||
                     c->state == KERNEL_CTX_WAITING);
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
 * R2：切入一个被定时器切出的用户上下文。
 *
 * arch_user_resume 会把本函数的返回点存进 prev->regs —— boot 之后被
 * 切回时从这里继续并直接返回。绝不能落回 kernel_ctx_switch 尾部的
 * switch_regs：那会恢复 ctx_preempt_to_boot 里 for(;;) 之前的死点，
 * 第二次切回 boot 时直接挂死。
 */
static bool switch_to_preempted(kernel_context_t *prev,
                                kernel_context_t *next, uint64_t irq_was)
{
        arch_user_resume(&prev->regs, next->preempt);
        arch_int_set(irq_was);
        return true;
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

        /*
         * R1（K-06）：切换临界区。
         *
         * current / 状态位 / CR3(satp) / TSS.RSP0(sscratch) 是一组
         * 必须原子换手的字段；timer 中断若在这里插入，ISR 会看到
         * 「current 已指向新上下文、而 CR3 还是旧上下文」的中间态 ——
         * 于是用新上下文的栈指针跑在旧地址空间上。单核且无锁的
         * 设计下，唯一的解法是把这半边窗口关中断。
         *
         * 恢复的是「被切换走那个上下文原有的中断状态」，不是无条件
         * 开中断：prev 若本来就是关中断运行的（例如基准测延迟时），
         * 恢复后必须继续关着。
         */
        uint64_t irq_was = arch_int_state();
        arch_int_set(0);

        if (prev && prev != &boot_ctx && prev->state == KERNEL_CTX_RUNNING)
                prev->state = KERNEL_CTX_READY;
        current = next;
        next->state = KERNEL_CTX_RUNNING;
        /* R2：切入一个上下文时清零它的节拍计数——看门狗只惩罚
         * 「连续若干个节拍从未让出」的用户上下文。 */
        next->run_ticks = 0;
        arch_ctx_enter(next);

        if (next->flags & KERNEL_CTX_F_PREEMPTED) {
                next->flags &= ~KERNEL_CTX_F_PREEMPTED;
                /* 中断保持关闭，iretq/sret 用用户保存的状态恢复。 */
                return switch_to_preempted(prev, next, irq_was);
        }

        arch_int_set(irq_was);
        kernel_ctx_switch_regs(&prev->regs, &next->regs);
        return true;
}

void kernel_ctx_exit(int status)
{
        kernel_context_t *me = current;
        me->exit_status = status;
        me->state = KERNEL_CTX_EXITED;
        me->wait_endpoint = 0;
        me->wait_deadline_ns = 0;
        me->wait_output_va = 0;
        me->wait_output_size = 0;

        /*
         * R1（L-02）：用户上下文退出时归还地址空间槽位与帧。
         * 顺序在「已标记退出、尚未切回」之间：此刻 CPU 还在用这一槽，
         * 但已经没有任何代码会再回到这里执行。
         */
        if (me->flags & KERNEL_CTX_F_USER)
                arch_user_ctx_free(me);

        /* 引导上下文退出无归处：拒绝并停机，不恢复未保存的 boot 帧。 */
        if (me == &boot_ctx)
                for (;;)
                        ;

        /*
         * R1（K-06）：与 kernel_ctx_switch 同一套临界区纪律。
         * current、地址空间、陷入栈必须一起换手；窗口内关中断，
         * 否则中断会看到「current 已是 boot 而 CR3/satp 还是用户表」。
         */
        arch_int_set(0);
        current = &boot_ctx;
        /* 切回引导上下文；boot 的 regs 由上次 switch 保存。 */
        arch_ctx_enter(&boot_ctx);

        /*
         * R1（K-01）：恢复中断。
         *
         * 到达这里的路径只有两条，而两条都带着「关中断」：
         *   - 系统调用退出：中断门进入时 CPU 清了 IF；
         *   - 异常终止：同样由中断门/陷阱进入，IF/SIE 已被清。
         * kernel_ctx_switch_regs 是 jmp，不碰 RFLAGS/sstatus，
         * 所以主循环会以关中断状态恢复运行 —— 定时器从此静默，
         * 执行层失去时间基准，而打印一切照旧，故障表現为「慢」而非「错」。
         * 主循环永远以开中断运行，因此这里显式恢复。
         */
        arch_int_set(1);

        kernel_ctx_switch_regs(&me->regs, &boot_ctx.regs);
        for (;;)
                ;  /* 不可达：切回后不再恢复到已退出上下文 */
}

/*
 * R2：定时器节拍回调（每个 tick 调一次，架构无关）。
 *
 * 监视当前上下文：如果是一个用户上下文且已连续占用
 * KERNEL_CTX_WATCHDOG_TICKS 个节拍而没有退出或让出，就按失控处理——
 * 强制退出该用户上下文（状态码 KERNEL_CTX_EXIT_WATCHDOG），
 * 执行服务（引导上下文）回到主循环继续物件推进。
 *
 * 这段代码跑在中断上下文，只做「查表 + 两条状态写 + 跳转」，
 * 不分配、不拿锁、不返回。与用户故障终止共用同一条退出路径，
 * 因此栈/页表/句柄的清理语义与普通用户退出完全一致。
 */
static void ctx_preempt_to_boot(kernel_context_t *me, void *frame)
{
        if (!arch_user_save_preempt(me, frame))
                return;

        me->flags |= KERNEL_CTX_F_PREEMPTED;
        me->state = me->wait_endpoint ? KERNEL_CTX_WAITING
                                      : KERNEL_CTX_READY;
        arch_int_set(0);
        current = &boot_ctx;
        arch_ctx_enter(&boot_ctx);
        arch_int_set(1);
        /* 保存当前内核返回点并回到 boot 的上次返回点。 */
        kernel_ctx_switch_regs(&me->regs, &boot_ctx.regs);
}

void kernel_ctx_user_tick(void *frame)
{
        kernel_context_t *me = current;

        if (me == NULL || me == &boot_ctx)
                return;
        if (!(me->flags & KERNEL_CTX_F_USER))
                return;
        if (me->state != KERNEL_CTX_RUNNING)
                return;
        me->run_ticks += 1;

        /* 可抢占上下文到时间片就切出，保留完整现场供以后恢复。 */
        if ((me->flags & KERNEL_CTX_F_PREEMPTABLE) &&
            me->run_ticks >= KERNEL_CTX_TIMESLICE_TICKS) {
                ctx_preempt_to_boot(me, frame);
                return;
        }

        if (me->run_ticks < KERNEL_CTX_WATCHDOG_TICKS)
                return;

        /* 非抢占上下文死循环：强制退出，执行服务不被饿死。 */
        kernel_ctx_exit(KERNEL_CTX_EXIT_WATCHDOG);
}

/*
 * P2-2：轮转游标。只覆盖 user_tick/rotate 的调度面；switch 的
 * 显式语义不变。
 */
static unsigned rr_cursor;

static bool ctx_wait_resolve(kernel_context_t *c)
{
        int64_t ready;
        int64_t result;
        uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES];

        if (!c->wait_endpoint)
                return true;
        ready = kernel_endpoint_ready(c->wait_endpoint, (int64_t)c->id);
        if (ready > 0) {
                result = kernel_endpoint_peek(c->wait_endpoint,
                                              (int64_t)c->id, msg);
                if (result == 0) {
                        if (!kernel_copyout(c->id, c->wait_output_va,
                                            msg, c->wait_output_size))
                                result = DONOS_E_INVAL;
                        else
                                result = kernel_endpoint_consume(
                                        c->wait_endpoint, (int64_t)c->id);
                }
        } else if (ready < 0) {
                result = ready;
        } else if (kernel_now_ns() >= c->wait_deadline_ns) {
                result = DONOS_E_TIMEOUT;
        } else {
                return false;
        }
#if defined(__x86_64__)
        c->preempt[0] = (uint64_t)result;
#elif defined(__riscv)
        c->preempt[8] = (uint64_t)result;
#endif
        c->wait_endpoint = 0;
        c->wait_deadline_ns = 0;
        c->wait_output_va = 0;
        c->wait_output_size = 0;
        return true;
}

bool kernel_ctx_rotate(void)
{
        if (current != &boot_ctx)
                return false;           /* 只从引导上下文调度 */

        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                kernel_context_t *w = &table[i];
                if (w->state != KERNEL_CTX_WAITING &&
                    !(w->state == KERNEL_CTX_READY && w->wait_endpoint))
                        continue;
                if (ctx_wait_resolve(w)) {
                        w->state = KERNEL_CTX_READY;
                        w->flags |= KERNEL_CTX_F_PREEMPTED;
                } else {
                        w->state = KERNEL_CTX_WAITING;
                }
        }

        for (unsigned k = 0; k < KERNEL_CONTEXT_MAX; k++) {
                kernel_context_t *c =
                        &table[(rr_cursor + k) % KERNEL_CONTEXT_MAX];

                if (c->state != KERNEL_CTX_READY ||
                    !(c->flags & KERNEL_CTX_F_USER) ||
                    !(c->flags & KERNEL_CTX_F_PREEMPTABLE))
                        continue;
                rr_cursor = (unsigned)((rr_cursor + k + 1) %
                                       KERNEL_CONTEXT_MAX);
                return kernel_ctx_switch(c->id);
        }
        return false;
}

bool kernel_ctx_wait_prepare(uint64_t endpoint, uint64_t output_va,
                             uint64_t output_size, uint64_t deadline_ns)
{
        kernel_context_t *me = current;

        if (!me || me == &boot_ctx || !(me->flags & KERNEL_CTX_F_USER) ||
            me->state != KERNEL_CTX_RUNNING || !endpoint || !output_va ||
            output_size != KERNEL_ENDPOINT_MSG_BYTES)
                return false;
        me->wait_endpoint = endpoint;
        me->wait_deadline_ns = deadline_ns;
        me->wait_output_va = output_va;
        me->wait_output_size = output_size;
        return true;
}

bool kernel_ctx_wait_park(void *frame)
{
        kernel_context_t *me = current;

        if (!me || me == &boot_ctx || !me->wait_endpoint ||
            !(me->flags & KERNEL_CTX_F_USER) ||
            me->state != KERNEL_CTX_RUNNING)
                return false;
        ctx_preempt_to_boot(me, frame);
        return true;
}

void kernel_ctx_wake_endpoint(uint64_t endpoint)
{
        if (!endpoint)
                return;
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++)
                if (table[i].state == KERNEL_CTX_WAITING &&
                    table[i].wait_endpoint == endpoint)
                        table[i].state = KERNEL_CTX_READY;
}

void kernel_ctx_yield(void *frame)
{
        kernel_context_t *me = current;

        if (me == NULL || me == &boot_ctx)
                return;                 /* 无害空操作，陷入路径照常返回 */
        if (!(me->flags & KERNEL_CTX_F_USER) ||
            me->state != KERNEL_CTX_RUNNING)
                return;

        /* 自愿让出：与时间片切出同一条保存/切换路径；恢复后从
         * 陷入返回点继续，返回值已由架构层写进帧（a0/rax = 0）。 */
        ctx_preempt_to_boot(me, frame);
}
