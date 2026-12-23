/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/context.h — 执行上下文：保存/恢复与句柄
 *
 * 契约（docs/executor-contract.md §5 C-01）：
 *   - 上下文退出路径不得触碰物件表；
 *   - ctx 句柄全局单调、绝不复用（计数器耗尽则拒绝创建，永不回绕）；
 *   - 创建拒绝栈区间回绕与与存活上下文的栈区间重叠；
 *   - 切换只保存/恢复寄存器，不理解运动。
 *
 * 这是机制层，不是运动基座：base/ 不感知进程。
 */
#ifndef DONOS_KERNEL_CONTEXT_H
#define DONOS_KERNEL_CONTEXT_H

#include <stdint.h>
#include <stdbool.h>

#define KERNEL_CONTEXT_MAX 8u

typedef uint64_t kernel_ctx_t;   /* 0 无效；非零带世代，不复用 */

/* 上下文入口函数：不返回。返回时由内核标记 EXITED。 */
typedef void (*kernel_ctx_entry_t)(void *arg);

/*
 * 保存的 callee-saved 寄存器 + 入口状态。
 * 布局由 arch/<arch>/context.{asm,S} 约定，C 侧不直接访问字段语义，
 * 但所有架构共用同一结构体尺寸，便于表项布局稳定。
 *   slot[0..12]  架构相关的 callee-saved 寄存器
 *   sp / rip     恢复时的栈顶与入口（首次切换后变为返回地址）
 * x86_64 用 slot[0..5] = rbx,rbp,r12..r15；
 * riscv64 用 slot[0..12] = ra,s0..s11（ra 占两份：保存点与返回点共用）。
 */
typedef struct {
        uint64_t slot[13];
        uint64_t sp;
        uint64_t rip;
} kernel_ctx_regs_t;

typedef enum {
        KERNEL_CTX_FREE = 0,
        KERNEL_CTX_READY,
        KERNEL_CTX_RUNNING,
        KERNEL_CTX_WAITING,
        KERNEL_CTX_EXITED,
        KERNEL_CTX_RETIRED,     /* 计数器耗尽：迁移保留值，当前实现统一拒绝创建 */
} kernel_ctx_state_t;

typedef struct {
        kernel_ctx_state_t state;
        uint64_t generation;    /* 创建序号（调试/审计用） */
        uint64_t id;            /* 全局句柄：单调递增，永不复用 */
        kernel_ctx_entry_t entry;
        void *arg;
        kernel_ctx_regs_t regs;
        void *stack_base;       /* 由调用者提供；内核不分配 */
        uint64_t stack_size;
        int exit_status;
        /*
         * C-02：用户上下文。
         * paging_root != 0 表示该上下文使用独立页表根（x86_64: CR3，
         * riscv64: satp，不含 MODE 位）；0 表示共用引导/内核地址空间。
         * user_rip/user_rsp 仅对用户上下文有意义。
         */
        uint64_t paging_root;
        uint64_t user_rip;
        uint64_t user_rsp;
        uint32_t flags;
        uint64_t priv;          /* 架构私有：用户上下文 = 页表池槽位（+1） */
        /*
         * R2（S-05/S-07）：该上下文自进入以来连续占用的定时器节拍数。
         * 用户上下文每累积足够多未被让出的节拍，说明它在死循环；
         * 守门狗会把它强制退出。离开用户态（切回引导）时清零。
         */
        uint64_t run_ticks;
        /*
         * R2 真抢占：仅 KERNEL_CTX_F_PREEMPTABLE 的用户上下文参与。
         * preempt 保存完整用户现场，布局由架构层定义（x86 20 项，
         * riscv64 33 项）；PREEMPTED 表示应经恢复原语而非普通入口切入。
         */
        uint64_t preempt[33];
        uint64_t wait_endpoint;
        uint64_t wait_deadline_ns;
        uint64_t wait_output_va;
        uint64_t wait_output_size;
} kernel_context_t;

#define KERNEL_CTX_F_USER        0x1u
#define KERNEL_CTX_F_PREEMPTABLE 0x2u
#define KERNEL_CTX_F_PREEMPTED   0x4u
#define KERNEL_CTX_TIMESLICE_TICKS 2u

/* 初始化上下文表。 */
void kernel_ctx_init(void);

/*
 * 创建上下文：在 stack_base..+stack_size 上构造初始帧，首次切换时
 * 从 entry(arg) 开始执行。返回非零句柄；失败返回 0（表满/参数非法）。
 */
kernel_ctx_t kernel_ctx_create(kernel_ctx_entry_t entry, void *arg,
                               void *stack_base, uint64_t stack_size);

/*
 * 创建用户上下文（C-02）：首次切换进入用户态（x86_64: CPL3 /
 * riscv64: U 态），PC=user_rip，栈顶 user_rsp，均为用户地址。
 * kstack_base/kstack_size 是该上下文的内核栈——陷入/中断时用它。
 * 用户页表由架构层私有构造：代码页 U+可执行，栈页 U+可写+禁执行，
 * 内核映射保持原样（内核态仍可读用户页以做将来的 copy-in/out）。
 * 失败（含页表构造失败）返回 0。
 */
kernel_ctx_t kernel_ctx_create_user(uint64_t user_rip, uint64_t user_rsp,
                                    void *kstack_base, uint64_t kstack_size);

/* 当前上下文是否用户上下文（陷入路径用它决定故障归属）。 */
bool kernel_ctx_current_is_user(void);

/* 只读查看一个上下文的内部状态（含架构私有字段；用于自检/调试）。 */
kernel_context_t *kernel_ctx_inspect(kernel_ctx_t ctx);

/* ---- 架构提供的中断状态与地址空间查询（R1：K-01 / K-03） ---- */

/* 当前中断使能状态：1 = 开中断，0 = 关中断。 */
uint64_t arch_int_state(void);
/* 直接设置中断使能状态。 */
void arch_int_set(uint64_t on);

/* 当前 CPU 是否仍运行在内核地址空间上（退出用户上下文后必须为真）。 */
bool arch_on_kernel_paging_root(void);

/* R2：自进入后连续占用的定时器节拍数上限，超过即判为失控并强制退出。 */
#define KERNEL_CTX_WATCHDOG_TICKS 50u
/* R2：失控用户上下文被系统强制退出时的状态码。 */
#define KERNEL_CTX_EXIT_WATCHDOG 124

/* 切换到 ctx。返回 false 表示句柄无效/已退出。 */
bool kernel_ctx_switch(kernel_ctx_t ctx);

/* 允许一个用户上下文被定时器切出并在以后恢复；非用户/无效句柄返回 false。 */
bool kernel_ctx_make_preemptable(kernel_ctx_t ctx);

/* 架构原语：保存/恢复被中断的完整用户现场。 */
bool arch_user_save_preempt(kernel_context_t *c, const void *frame);
/*
 * 注意：arch_user_resume 绝不能声明为 noreturn。
 * 它内部经 iretq/sret 直接进入用户态、确实不会沿正常路径返回，
 * 但它会把「调用返回点」保存进 prev->regs 作为 boot 的可恢复续点；
 * 若声明为 noreturn，编译器在调用后不生成任何续点代码，保存的
 * 返回地址就会指向链接器排布的下一个函数（实测是 kernel_ctx_exit
 * 的入口）—— 第二次切回 boot 时直接落进去，命中 boot 退出守卫的
 * for(;;)，无声挂死。声明为普通函数后，编译器在调用后生成真实
 * 续点（arch_int_set + return），ABI 保证其所需值都在 callee-saved
 * 寄存器与栈里，恰与 switch_regs 恢复的范围一致。
 */
void arch_user_resume(kernel_ctx_regs_t *save, const uint64_t *frame);

/*
 * R2：定时器节拍回调（每个 tick 调一次，架构无关）。
 * 监视当前上下文：如果是一个用户上下文且已连续占用
 * KERNEL_CTX_WATCHDOG_TICKS 个节拍而没有退出或让出，
 * 就按失控处理——强制退出该用户上下文，执行服务回到引导上下文。
 */
void kernel_ctx_user_tick(void *frame);

/*
 * P2-2：可运行队列调度。
 *
 * kernel_ctx_rotate() 从引导上下文调用（主循环每轮一次）：
 * 按轮转顺序挑一个 READY 的用户上下文切入一个时间片；时间片由
 * 定时器抢占结束（或其自行让出/退出），控制权自然回到调用者。
 * 只调度已标记可抢占的上下文——未标记的仍由显式 switch/看门狗
 * 管理。无就绪上下文返回 false（发布镜像常态：无用户上下文）。
 */
bool kernel_ctx_rotate(void);

/*
 * 用户态自愿让出（sys_yield 的架构层入口）：
 * 保存完整用户现场（与时间片切出同一条路径）、切回引导上下文；
 * 恢复后从陷入返回点（ecall/int 0x80 的下一条指令）继续，返回值 0
 * 由架构层在保存前写入帧。非用户上下文调用是无害的空操作。
 */
void kernel_ctx_yield(void *frame);
bool kernel_ctx_wait_prepare(uint64_t endpoint, uint64_t output_va,
                             uint64_t output_size, uint64_t deadline_ns);
bool kernel_ctx_wait_park(void *frame);
void kernel_ctx_wake_endpoint(uint64_t endpoint);

/* 当前上下文句柄；0 表示引导上下文（主循环）。 */
kernel_ctx_t kernel_ctx_current(void);

/* 当前上下文退出：标记 EXITED，切回引导上下文。不返回。 */
void kernel_ctx_exit(int status) __attribute__((noreturn));

/* 查询：句柄是否仍指向存活（READY/RUNNING）上下文。 */
bool kernel_ctx_alive(kernel_ctx_t ctx);

/* 退出状态查询；非 EXITED 返回 false。 */
bool kernel_ctx_exit_status(kernel_ctx_t ctx, int *status);

#endif
