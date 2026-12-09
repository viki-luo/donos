/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel_verify.c — C-01 自检：系统调用入口与执行上下文（仅自检构建）
 *
 * 验收项（docs/executor-contract.md §5 C-01；docs/syscall-abi.md §1）：
 *   1. int 0x80 / ecall 返回 E_NOSYS，且约定保留寄存器逐位不变；
 *   2. sys_time_read 返回非负单调时间，两次调用不回退；
 *   3. sys_yield 返回 0；
 *   4. 上下文创建、切换、入口执行、退出状态可查、切回引导上下文；
 *   5. 退出后旧句柄不复活、不能再切换；
 *   6. 超过 KERNEL_CONTEXT_MAX 创建返回 0；
 *   7. 退出路径不触碰物件表（object_step_count 等在上下文退出前后不变）。
 *
 * 这里不验证用户态隔离、能力权限、端点队列（C-02/C-04/IPC 阶段）。
 */
#include "context.h"
#include "syscall.h"
#include "syscall_user.h"
#include "../../include/donos/abi_v1.h"
#include "../../base/include/base.h"
#include "../../base/include/object.h"
#include <stdint.h>

extern void arch_puts(const char *s);
extern void arch_putdec(uint64_t v);

static unsigned failures;

static void check(const char *what, bool ok)
{
        arch_puts("  ");
        arch_puts(ok ? "ok   " : "FAIL ");
        arch_puts(what);
        arch_puts("\n");
        if (!ok)
                failures++;
}

/* ---- 保留寄存器探针 ----
 * 把魔数放进所有 ABI 保留寄存器，调用 int 0x80，再比对。
 * 用 volatile 阻止编译器把值缓存在别处；每个寄存器单独读一次。
 */
#if defined(__x86_64__)
static uint64_t probe_rbx, probe_rbp, probe_r12, probe_r13, probe_r14, probe_r15;

/*
 * 把魔数放进全部 ABI 保留寄存器，执行 int 0x80，再读回。
 * 所有寄存器都用显式命名变量，不依赖编译器分配；nr 经内存传入。
 * 返回值经 rax 带回（"+r"），其它寄存器经全局变量读回。
 */
static int64_t syscall_with_probe(uint64_t nr)
{
        register uint64_t rax __asm__("rax") = nr;
        register uint64_t rdi __asm__("rdi") = 0;
        register uint64_t rsi __asm__("rsi") = 0;
        register uint64_t rdx __asm__("rdx") = 0;
        register uint64_t rcx __asm__("rcx") = 0;
        register uint64_t r8  __asm__("r8")  = 0;
        register uint64_t r9  __asm__("r9")  = 0;
        __asm__ volatile(
                "movabsq $0x1111111111111111, %%rbx\n\t"
                "movabsq $0x2222222222222222, %%rbp\n\t"
                "movabsq $0x3333333333333333, %%r12\n\t"
                "movabsq $0x4444444444444444, %%r13\n\t"
                "movabsq $0x5555555555555555, %%r14\n\t"
                "movabsq $0x6666666666666666, %%r15\n\t"
                "int    $0x80\n\t"
                "movq   %%rbx, %[rbx]\n\t"
                "movq   %%rbp, %[rbp]\n\t"
                "movq   %%r12, %[r12]\n\t"
                "movq   %%r13, %[r13]\n\t"
                "movq   %%r14, %[r14]\n\t"
                "movq   %%r15, %[r15]\n\t"
                : [rbx] "=m"(probe_rbx), [rbp] "=m"(probe_rbp),
                  [r12] "=m"(probe_r12), [r13] "=m"(probe_r13),
                  [r14] "=m"(probe_r14), [r15] "=m"(probe_r15),
                  "+r"(rax), "+r"(rdi), "+r"(rsi), "+r"(rdx),
                  "+r"(rcx), "+r"(r8), "+r"(r9)
                :
                : "r11", "memory", "rbx", "rbp", "r12", "r13", "r14", "r15");
        return (int64_t)rax;
}
#elif defined(__riscv)
static uint64_t probe_s0, probe_s1, probe_s2, probe_s3;

/* C-02 建立 U 态后启用；C-01 阶段 S 态 ecall 被 OpenSBI 拦截。 */
__attribute__((unused))
static int64_t syscall_with_probe(uint64_t nr)
{
        register int64_t a0 __asm__("a0") = 0;
        register uint64_t a7 __asm__("a7") = nr;
        register uint64_t t0 __asm__("t0");
        register uint64_t t1 __asm__("t1");
        __asm__ volatile(
                "li     t0, 0x11111111\n\t"
                "slli   t0, t0, 32\n\t"
                "ori    t0, t0, 1\n\t"        /* s0 魔数 */
                "mv     s0, t0\n\t"
                "li     t1, 0x22222222\n\t"
                "slli   t1, t1, 32\n\t"
                "ori    t1, t1, 2\n\t"
                "mv     s1, t1\n\t"
                "li     t0, 0x33333333\n\t"
                "slli   t0, t0, 32\n\t"
                "ori    t0, t0, 3\n\t"
                "mv     s2, t0\n\t"
                "li     t1, 0x44444444\n\t"
                "slli   t1, t1, 32\n\t"
                "ori    t1, t1, 4\n\t"
                "mv     s3, t1\n\t"
                "ecall\n\t"
                "mv     %[s0_o], s0\n\t"
                "mv     %[s1_o], s1\n\t"
                "mv     %[s2_o], s2\n\t"
                "mv     %[s3_o], s3\n\t"
                : [s0_o] "=r"(probe_s0), [s1_o] "=r"(probe_s1),
                  [s2_o] "=r"(probe_s2), [s3_o] "=r"(probe_s3),
                  "+r"(a0), "+r"(t0), "+r"(t1)
                : [nr] "r"(a7)
                : "memory", "s0", "s1", "s2", "s3");
        return a0;
}
#else
#error unsupported architecture
#endif

/*
 * riscv64：S 态 ecall 是 SBI 调用，被 OpenSBI 在 M 态拦截，到不了 stvec。
 * 用户态 ecall（scause 8）入口已就位（trap.c），但只能在 C-02 建立
 * U 态后由真实用户调用验证。C-01 的 riscv64 自检只验证上下文切换；
 * 上下文退出直接调 kernel_ctx_exit，不走系统调用。
 */
#if defined(__riscv)
#define DONOS_C01_HAS_SYSCALL 0
#else
#define DONOS_C01_HAS_SYSCALL 1
#endif

/* ---- 上下文入口 ---- */

static uint64_t ctx_arg_seen;
static volatile int ctx_ran;

static void ctx_entry(void *arg)
{
        ctx_arg_seen = (uint64_t)(uintptr_t)arg;
        ctx_ran = 1;
#if DONOS_C01_HAS_SYSCALL
        /* 在上下文里调用 sys_exit：应切回引导上下文并记录状态。 */
        syscall1(DONOS_SYS_EXIT, 42);
#else
        kernel_ctx_exit(42);
#endif
        /* 不应到达：若到达则 ctx_ran 被改写，断言「切回引导」会失败。 */
        ctx_ran = -1;
}

static void ctx_entry_return(void *arg)
{
        /* 不调用 sys_exit，直接返回：trampoline 应隐式 exit(0)。 */
        ctx_arg_seen = (uint64_t)(uintptr_t)arg;
        ctx_ran = 2;
}

static uint8_t stack_a[4096] __attribute__((aligned(16)));
static uint8_t stack_b[4096] __attribute__((aligned(16)));
static uint8_t stacks[KERNEL_CONTEXT_MAX + 1][1024] __attribute__((aligned(16)));

unsigned kernel_verify(void)
{
        failures = 0;
        arch_puts("\n--- kernel: syscall entry and execution contexts (C-01) ---\n\n");

#if DONOS_C01_HAS_SYSCALL
        /* ---- 1. E_NOSYS 与保留寄存器 ---- */
        int64_t r = syscall_with_probe(0x7FFFFFFFu);   /* 未定义调用号 */
        check("an unknown syscall number returns E_NOSYS", r == DONOS_E_NOSYS);
#if defined(__x86_64__)
        check("rbx is preserved across int 0x80",
              probe_rbx == UINT64_C(0x1111111111111111));
        check("rbp is preserved across int 0x80",
              probe_rbp == UINT64_C(0x2222222222222222));
        check("r12 is preserved across int 0x80",
              probe_r12 == UINT64_C(0x3333333333333333));
        check("r13 is preserved across int 0x80",
              probe_r13 == UINT64_C(0x4444444444444444));
        check("r14 is preserved across int 0x80",
              probe_r14 == UINT64_C(0x5555555555555555));
        check("r15 is preserved across int 0x80",
              probe_r15 == UINT64_C(0x6666666666666666));
#elif defined(__riscv)
        check("s0 is preserved across ecall", probe_s0 == UINT64_C(0x1111111100000001));
        check("s1 is preserved across ecall", probe_s1 == UINT64_C(0x2222222200000002));
        check("s2 is preserved across ecall", probe_s2 == UINT64_C(0x3333333300000003));
        check("s3 is preserved across ecall", probe_s3 == UINT64_C(0x4444444400000004));
#endif

        r = syscall1(DONOS_SYS_MOTION_APPLY, 0);
        check("sys_motion_apply is honestly E_NOSYS before C-02/C-04",
              r == DONOS_E_NOSYS);
        r = syscall1(DONOS_SYS_OBJECT_READ, 0);
        check("sys_object_read is honestly E_NOSYS before C-02",
              r == DONOS_E_NOSYS);

        /* ---- 2. sys_time_read ---- */
        int64_t t1 = syscall0(DONOS_SYS_TIME_READ);
        int64_t t2 = syscall0(DONOS_SYS_TIME_READ);
        check("sys_time_read returns a non-negative time", t1 >= 0);
        check("sys_time_read does not go backwards", t2 >= t1);

        /* ---- 3. sys_yield ---- */
        check("sys_yield returns 0 in cooperative C-01",
              syscall0(DONOS_SYS_YIELD) == 0);
#else
        arch_puts("  note riscv64: syscall entry awaits C-02 user mode "
                  "(S-mode ecall is intercepted by OpenSBI as an SBI call)\n");
#endif

        /* ---- 4. 上下文创建/切换/退出 ---- */
        kernel_ctx_init();
        check("boot context has handle 0", kernel_ctx_current() == 0);

        kernel_ctx_t a = kernel_ctx_create(ctx_entry, (void *)0x1234,
                                           stack_a, sizeof stack_a);
        check("a context is created with a non-zero handle", a != 0);
        check("the new context is alive", kernel_ctx_alive(a));

        /* 退出路径不得触碰物件表：对一个已存在的物件记录步数做对照。 */
        wire_t probe = object_plug(2, 1000000);
        u64 steps_before = object_step_count(probe);

        ctx_ran = 0;
        check("switching to the new context succeeds", kernel_ctx_switch(a));
        check("the context entry ran", ctx_ran == 1);
        check("the entry received its argument", ctx_arg_seen == 0x1234);
        check("control returned to the boot context", kernel_ctx_current() == 0);
        check("the exited context is no longer alive", !kernel_ctx_alive(a));
        int status = -99;
        check("the exit status is readable", kernel_ctx_exit_status(a, &status));
        check("the exit status is 42", status == 42);
        check("a dead context cannot be switched to again", !kernel_ctx_switch(a));
        check("the exit path did not advance any object",
              object_step_count(probe) == steps_before);

        /* ---- 5. 隐式 exit(0) ---- */
        kernel_ctx_t b = kernel_ctx_create(ctx_entry_return, (void *)0x5678,
                                           stack_b, sizeof stack_b);
        check("a returning context is created", b != 0);
        ctx_ran = 0;
        kernel_ctx_switch(b);
        check("the returning context ran", ctx_ran == 2);
        check("a returned context exited implicitly with status 0",
              kernel_ctx_exit_status(b, &status) && status == 0);
        check("the two contexts got distinct handles", a != b);

        /* ---- 6. 句柄不复用 ---- */
        kernel_ctx_t c = kernel_ctx_create(ctx_entry_return, 0, stack_a, sizeof stack_a);
        check("a reused slot gets a fresh handle", c != 0 && c != a && c != b);
        kernel_ctx_switch(c);
        check("the old handle a is still dead after reuse", !kernel_ctx_alive(a));

        /* ---- 7. 容量上限：一直创建直到表满 ---- */
        kernel_ctx_t made[KERNEL_CONTEXT_MAX];
        unsigned count = 0;
        for (unsigned i = 0; i < KERNEL_CONTEXT_MAX; i++) {
                made[i] = kernel_ctx_create(ctx_entry_return, 0,
                                            stacks[i], sizeof stacks[i]);
                if (made[i] == 0)
                        break;
                count++;
        }
        check("the context table eventually fills", count >= 1);
        check("creating beyond capacity returns 0",
              kernel_ctx_create(ctx_entry_return, 0, stacks[KERNEL_CONTEXT_MAX],
                                sizeof stacks[KERNEL_CONTEXT_MAX]) == 0);

        /*
         * 清理自检创建的物件：它们的周期与 bench 的 endurance 调度不同，
         * 留在表里会让「每个调度步都执行」的断言失真。
         */
        object_unplug(probe);

#if DONOS_C01_HAS_SYSCALL
        const kernel_syscall_stats_t *st = kernel_syscall_stats();
        arch_puts("  note syscall calls = ");
        arch_putdec(st->calls);
        arch_puts(", E_NOSYS = ");
        arch_putdec(st->nosys_calls);
        arch_puts("\n");
#endif

        arch_puts("\n  kernel failures = ");
        arch_putdec(failures);
        arch_puts("\n");
        return failures;
}
