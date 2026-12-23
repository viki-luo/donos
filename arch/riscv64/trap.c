/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * trap.c — riscv64 陷阱处理（QEMU virt + OpenSBI）
 *
 * 为什么需要这一层：没有它，任何异常都会让内核看起来像卡死或重启。
 * 有了它，异常会打印 scause / sepc / stval 后停机，定时器中断才能累加节拍。
 *
 * 定时器用 CLINT 的 mtimecmp：写完下一次比较值后返回，由 sret 回到被
 * 中断的代码。基座与执行层都不知道中断的存在。
 */
#include "arch.h"
#include "../../kernel/include/context.h"
#include "../../kernel/include/syscall.h"

/* C-02：用户上下文受控退出。 */
extern void kernel_ctx_exit(int status) __attribute__((noreturn));
/* R1（K-07）：故障归因需要上下文身份。 */
extern kernel_ctx_t kernel_ctx_current(void);

/*
 * 定时器必须通过 SBI 调用设置，不能直接写 CLINT 的 mtimecmp。
 *
 * 原因不是「不方便」，而是权限：OpenSBI 用 PMP 把 CLINT（0x02000000，
 * 32 KiB）设为 S 态无任何访问权限 —— 实测 pmpcfg0 的第 4 个条目
 * （0x18，NAPOT，R=W=X=0），而覆盖全地址空间的高编号条目 RWX 优先级
 * 更低。S 态直接读 mtime 得到 scause 5，直接写 mtimecmp 得到 scause 7。
 *
 * 因此用 SBI TIME 扩展（EID 0x54494D45，FID 0）请求 M 态代为编程。
 * time CSR 本身仍可读（mcounteren 已放开），用它取绝对时刻。
 */
#define SBI_EID_TIME      0x54494D45UL   /* "TIME" */
#define SBI_EID_TIME_OLD  0x00UL         /* 旧式 set_timer */

#define SCAUSE_INT     0x8000000000000000ULL
#define SCAUSE_CODE    0xFFULL
#define IRQ_S_TIMER    5

static volatile u64 tick_count;

extern void trap_entry(void);

typedef struct {
        volatile bool armed;
        volatile bool seen;
        u64 cause;
        u64 sepc;
        u64 stval;
        u64 resume;
        u64 observed_cause;
        u64 observed_sepc;
        u64 observed_stval;
} expected_fault_t;

static expected_fault_t expected_fault;

/* user.c 提供：sscratch ← 专用陷入栈顶。 */
extern void arch_set_trap_stack(void);

void arch_trap_init(void)
{
        /*
         * R2：武装 stvec 之前必须先就绪 sscratch —— 陷入栈协议要求
         * 每个陷阱入口都能从 sscratch 取到专用陷入栈顶；它若还是
         * 复位值 0，第一个陷阱就会 sp←0 并立即崩溃。
         */
        arch_set_trap_stack();
        u64 vec = (u64)(uintptr_t)trap_entry;
        __asm__ volatile("csrw stvec, %0" :: "r"(vec) : "memory");
}

void arch_fault_expect(u64 cause, u64 sepc, u64 stval, u64 resume)
{
        expected_fault.seen = false;
        expected_fault.cause = cause;
        expected_fault.sepc = sepc;
        expected_fault.stval = stval;
        expected_fault.resume = resume;
        expected_fault.observed_cause = 0;
        expected_fault.observed_sepc = 0;
        expected_fault.observed_stval = 0;
        __asm__ volatile("" ::: "memory");
        expected_fault.armed = true;
}

bool arch_fault_result(u64 *cause, u64 *sepc, u64 *stval)
{
        __asm__ volatile("" ::: "memory");
        if (cause != 0)
                *cause = expected_fault.observed_cause;
        if (sepc != 0)
                *sepc = expected_fault.observed_sepc;
        if (stval != 0)
                *stval = expected_fault.observed_stval;
        return expected_fault.seen && !expected_fault.armed;
}

static void halt(void)
{
        for (;;)
                __asm__ volatile("wfi");
}

/*
 * 请求 M 态把下一次定时器中断设在绝对时刻 when（time 计数单位）。
 * 返回 0 表示成功。
 */
static long sbi_set_timer(u64 when)
{
        register long a0 __asm__("a0") = (long)when;
        register long a6 __asm__("a6") = 0;
        register long a7 __asm__("a7") = (long)SBI_EID_TIME;

        __asm__ volatile("ecall"
                         : "+r"(a0)
                         : "r"(a6), "r"(a7)
                         : "memory");
        return a0;
}

/* 太旧的 OpenSBI 不认 TIME 扩展，退回旧式 EID 0；只在首次失败时报一次。 */
static bool sbi_reported;

static void timer_set(u64 when)
{
        if (sbi_set_timer(when) == 0)
                return;

        register long a0 __asm__("a0") = (long)when;
        register long a7 __asm__("a7") = (long)SBI_EID_TIME_OLD;
        __asm__ volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");

        if (a0 != 0 && !sbi_reported) {
                arch_puts("!! SBI set_timer failed, timer will not fire\n");
                sbi_reported = true;
        }
}

/*
 * 下一次性比较值由上一次推算，不读 mtime：省下一次 SBI 调用，
 * 也让节拍间隔不受中断响应延迟影响。
 * tick_cycles 是当前的节拍宽度：额定值 ARCH_TICK_CYCLES，
 * 中断风暴测试经 arch_timer_hz() 临时调小、再恢复。
 */
static u64 next_cmp;
static u64 tick_cycles = ARCH_TICK_CYCLES;

void arch_timer_hz(u32 hz)
{
        if (hz == 0)
                hz = 1;
        if ((u64)hz > ARCH_TIME_HZ)
                hz = (u32)ARCH_TIME_HZ;

        tick_cycles = ARCH_TIME_HZ / hz;
        if (tick_cycles == 0)
                tick_cycles = 1;

        /* 让新宽度立即生效：从「现在」重新装订一次。 */
        next_cmp = arch_time() + tick_cycles;
        timer_set(next_cmp);
}

void arch_timer_init(u64 hart)
{
        (void)hart;                     /* 单 hart 运行，SBI 调用隐式使用它 */

        /*
         * 静态初值必须在引导清零之后仍然存在。
         *
         * riscv64 的 .data 与 .bss 共处一个输出段；早先 __bss_start 被定义
         * 在 .data 的开头，boot.S 的清零循环于是把整个 .data 的初值抹掉。
         * 这类缺陷平时无声，只有在「真的存在非零初值」时才显形：
         * tick_cycles 被清零后节拍宽度为 0，截止时刻永不过期，
         * 中断变成无限风暴，主循环被彻底饿死。
         * 因此这里显式核对一次，并把结论打印成门禁可抓的标记。
         */
        if (tick_cycles != ARCH_TICK_CYCLES) {
                arch_puts("  !! .data initializer lost: tick_cycles = ");
                arch_putdec(tick_cycles);
                arch_puts(" (expected ");
                arch_putdec(ARCH_TICK_CYCLES);
                arch_puts(")\n");
                tick_cycles = ARCH_TICK_CYCLES;  /* 先让系统能跑，错误已报出 */
        } else {
                arch_puts("  ok   .data initializer survived boot\n");
        }

        /* 陷阱向量必须先装好，再打开中断。 */
        arch_trap_init();

        next_cmp = arch_time() + ARCH_TICK_CYCLES;
        timer_set(next_cmp);

        /* sie.STIE = bit 5：允许 S 态定时器中断 */
        __asm__ volatile("li t0, 32\n\tcsrs sie, t0" ::: "t0");
}

void arch_irq_enable(void)
{
        /* sstatus.SIE = bit 1 */
        __asm__ volatile("li t0, 2\n\tcsrs sstatus, t0" ::: "t0");
}

void arch_irq_disable(void)
{
        __asm__ volatile("li t0, 2\n\tcsrc sstatus, t0" ::: "t0");
}

/*
 * R1（K-01）：陷入时硬件清 sstatus.SIE，而上下文切换只是 jmp、
 * 不恢复它。用户上下文退出后会带着 SIE=0 回到主循环，定时器
 * 随之静默。这两兄弟让退出路径能显式恢复中断状态。
 */
uint64_t arch_int_state(void)
{
        u64 s;

        __asm__ volatile("csrr %0, sstatus" : "=r"(s));
        return (s & 0x2ULL) ? 1u : 0u;
}

void arch_int_set(uint64_t on)
{
        if (on)
                arch_irq_enable();
        else
                arch_irq_disable();
}

u64 arch_ticks(void)
{
        return tick_count;
}

/*
 * 由 traps.S 调用。scause 最高位为 1 表示中断，否则为异常。
 * frame 指向保存的 x1（ra）；a0..a7 位于 +64/+8/+16/+24/+32/+40/+48/+120。
 * 返回恢复地址（sepc）。
 */
u64 trap_dispatch(u64 scause, u64 sepc, u64 stval, u64 *frame)
{
        if (scause & SCAUSE_INT) {
                u64 code = scause & SCAUSE_CODE;

                if (code == IRQ_S_TIMER) {
                        tick_count++;
                        next_cmp += tick_cycles;
                        /* 必须先重装下一次比较值再调用看门狗：它可能
                         * 因失控用户而不返回（经 kernel_ctx_exit 切回
                         * 引导）。否则下一次定时器永不触发，执行服务饿死。 */
                        timer_set(next_cmp);
                        /* R2：时间片切出；非抢占上下文由看门狗兜底。 */
                        kernel_ctx_user_tick(frame);
                        return sepc;
                }

                arch_puts("\n!! unexpected interrupt, code = ");
                arch_putdec(code);
                arch_puts("\n");
                halt();
        }

        /*
         * scause 9 = ecall from S-mode。C-01 阶段没有用户态，系统调用
         * 从 S 态发起；U 态 ecall（scause 8）属于 C-02 用户态隔离。
         * ABI（docs/syscall-abi.md §1）：调用号 a7，参数 a0..a5，
         * 返回值 a0；返回 sepc+4 跳过 ecall 指令本身。
         */
        /*
         * scause 8 = ecall from U-mode：用户态系统调用入口（ABI §1）。
         * 调用号 a7，参数 a0..a5，返回值 a0；返回 sepc+4 跳过 ecall 本身。
         *
         * 注意：S 态自己的 ecall（scause 9）是 SBI 调用，由 OpenSBI 在
         * M 态拦截，永远到不了这里。因此本入口只能在 C-02 建立用户态
         * 之后由真实 U 态调用验证；C-01 的 riscv64 自检跳过 ecall 探针。
         */
        if (scause == 8) {
                int64_t ret = kernel_syscall_dispatch(
                        frame[15],                 /* a7 = x17: +120 */
                        frame[8],                  /* a0 = x10: +64  */
                        frame[9],                  /* a1 = x11: +72  */
                        frame[10],                 /* a2 = x12: +80  */
                        frame[11],                 /* a3 = x13: +88  */
                        frame[12],                 /* a4 = x14: +96  */
                        frame[13]);                /* a5 = x15: +104 */
                if (ret == DONOS_E_BLOCKED) {
                        __asm__ volatile("csrw sepc, %0" ::
                                         "r"(sepc + 4) : "memory");
                        if (kernel_ctx_wait_park(frame))
                                return sepc + 4;
                        ret = DONOS_E_INVAL;
                }
                frame[8] = (u64)ret;               /* 写回 a0 */

                /*
                 * P2-2：sys_yield 不 sret 回用户态——写回 a0=0 后按
                 * 完整现场保存并切回引导上下文。riscv 的 sepc 指向
                 * ecall 本身（不像 x86 的 int 帧指向下一条指令），
                 * 让出保存的恢复点必须是 epc+4，否则恢复后重新执行
                 * yield ecall，上下文永远停在第一次让出（实测）。
                 */
                if (frame[15] == DONOS_SYS_YIELD) {
                        __asm__ volatile("csrw sepc, %0" ::
                                         "r"(sepc + 4) : "memory");
                        kernel_ctx_yield(frame);
                }
                return sepc + 4;
        }

        /*
         * C-02：来自 U 态的异常 → 受控终止该上下文，内核与其他上下文继续。
         * sstatus.SPP = 0 表示陷入前在 U 态。ecall（scause 8）已在上面处理，
         * 这里覆盖页故障（12/13/15）、非法指令（2）等所有其它 U 态异常。
         */
        {
                u64 sstatus;

                __asm__ volatile("csrr %0, sstatus" : "=r"(sstatus));
                if ((sstatus & 0x100ULL) == 0) {
                        /*
                         * R1（K-07）：与 x86_64 同一套归因字段 ——
                         * 上下文、故障类型、PC、地址。少了「上下文」，
                         * 多个用户上下文并存时就无法从日志判断是谁崩的。
                         */
                        arch_puts("\n!! user context fault — terminating the context\n");
                        arch_puts("   ctx    = ");
                        arch_putdec(kernel_ctx_current());
                        arch_puts("\n   scause = ");
                        arch_putdec(scause);
                        arch_puts("\n   sepc   = 0x");
                        arch_puthex64(sepc);
                        arch_puts("\n   stval  = 0x");
                        arch_puthex64(stval);
                        arch_puts("\n");
                        kernel_ctx_exit(128 + (int)scause);
                }
                if ((sstatus & 0x100ULL) != 0) {
                        /*
                         * R1（K-07）：S 态异常是内核自身缺陷，必须与
                         * 用户故障分开标记，否则「内核写坏自己」会被
                         * 记成一次普通用户崩溃。
                         */
                        arch_puts("\n!! kernel-mode exception (not a user fault)\n");
                        arch_puts("   ctx    = ");
                        arch_putdec(kernel_ctx_current());
                        arch_puts("   scause = ");
                        arch_putdec(scause);
                        arch_puts("   sepc   = 0x");
                        arch_puthex64(sepc);
                        arch_puts("\n");
                }
        }

        if (expected_fault.armed) {
                expected_fault.observed_cause = scause;
                expected_fault.observed_sepc = sepc;
                expected_fault.observed_stval = stval;

                if (scause == expected_fault.cause &&
                    sepc == expected_fault.sepc &&
                    stval == expected_fault.stval) {
                        u64 resume = expected_fault.resume;
                        expected_fault.armed = false;
                        expected_fault.seen = true;
                        __asm__ volatile("" ::: "memory");
                        return resume;
                }

                arch_puts("\n!! expected MMU fault mismatch");
                expected_fault.armed = false;
        }

        arch_puts("\n!! CPU exception\n  scause = 0x");
        arch_puthex64(scause);
        arch_puts("\n  sepc   = 0x");
        arch_puthex64(sepc);
        arch_puts("\n  stval  = 0x");
        arch_puthex64(stval);
        arch_puts("\n");

        halt();
        return sepc;
}
