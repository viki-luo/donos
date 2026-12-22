/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * idt.c — IDT、8259 PIC、PIT 与异常派发
 *
 * 为什么先做这一层：在这之前，任何 CPU 异常都会变成三重故障，
 * 表现为「串口突然不出字了」，没有任何线索。有了 IDT，异常会明确
 * 打印向量号、错误码和出错指令地址 —— 这是后面一切调试的地基。
 *
 * 这一层属于架构，不属于基座。定时器是「机器的时间」，基座不持有时间：
 * 基座只负责把运动事件交给物件，此后物件按自己的节拍继续运动。
 */
#include "arch.h"
#include "../../kernel/include/context.h"

/* ------------------------------------------------------------------ */
/* IDT                                                                 */
/* ------------------------------------------------------------------ */

#define IDT_ENTRIES 256

typedef struct __attribute__((packed)) {
        u16 off_low;
        u16 selector;
        u8  ist;
        u8  type_attr;
        u16 off_mid;
        u32 off_high;
        u32 reserved;
} idt_entry_t;

typedef struct __attribute__((packed)) {
        u16 limit;
        u64 base;
} idtr_t;

static idt_entry_t idt[IDT_ENTRIES];
static idtr_t       idtr;

/* 由 isr.asm 提供：48 个向量存根地址，以及给未使用向量用的空存根 */
extern const u64 isr_stub_table[48];
extern void      isr_spurious(void);
extern void      isr_syscall(void);      /* 向量 0x80：int 0x80 系统调用入口 */

/* 引导阶段的 64 位代码段选择子（见 boot.asm 的 GDT） */
#define KERNEL_CS 0x08
#define SYSCALL_VECTOR 0x80

/*
 * R2：全部向量 ist=1（专用中断栈，见 user.c 的 tss_init）。
 *
 * 陷入（中断/异常/系统调用）绝不在「当前上下文的调用栈」上压帧。
 * R2 真抢占之后，boot_ctx.regs 里保存着可恢复的内核续点
 * （switch_to_preempted 的返回点），其栈帧位于 boot 调用栈的中部；
 * 若定时器 ISR 继续压在 boot 栈顶（RSP0），帧深一旦越过该续点的
 * rsp，就会踩坏续点的活帧 —— 实测正是如此：第二次抢占跳回 boot 后，
 * 续点带着被 ISR 覆盖的栈帧跳进 kernel_ctx_exit 的 boot 守卫
 * for(;;)，无声挂死。
 *
 * IST1 让所有向量（含 int 0x80 与全部异常）固定切换到独立栈；
 * 从陷入路径跳走的退出（抢占/看门狗终止）只是放弃 IST 上的帧，
 * 下次陷入从栈顶重新开始，互不污染。
 */
static void idt_set(u32 v, u64 handler)
{
        idt[v].off_low    = (u16)(handler & 0xFFFFu);
        idt[v].selector   = KERNEL_CS;
        idt[v].ist        = 1;      /* R2：全部向量走专用中断栈 */
        idt[v].type_attr  = 0x8E;   /* present | DPL=0 | 64 位中断门 */
        idt[v].off_mid    = (u16)((handler >> 16) & 0xFFFFu);
        idt[v].off_high   = (u32)(handler >> 32);
        idt[v].reserved   = 0;
}

/* user.c 提供：TSS 就绪（IST1 ← 专用中断栈顶），必须在 lidt 前调用。 */
extern void arch_trap_stack_init(void);

void arch_idt_init(void)
{
        /* R2：IDT 全向量 ist=1，武装前先就绪 IST1，否则首个中断即三重故障。 */
        arch_trap_stack_init();

        for (u32 v = 0; v < IDT_ENTRIES; v++)
                idt_set(v, (u64)(uintptr_t)&isr_spurious);

        for (u32 v = 0; v < 48; v++)
                idt_set(v, isr_stub_table[v]);

        /*
         * 系统调用入口（ABI §1：int 0x80）。C-02 起开放 DPL=3：
         * 用户态（CPL=3）可触发 int 0x80；内核态入口同样可用。
         * 独立存根使系统调用帧与异常帧同布局但派发路径分离。
         */
        idt_set(SYSCALL_VECTOR, (u64)(uintptr_t)&isr_syscall);
        idt[SYSCALL_VECTOR].type_attr = 0xEE;   /* present | DPL=3 | 64 位中断门 */

        idtr.limit = (u16)(sizeof(idt) - 1);
        idtr.base  = (u64)(uintptr_t)&idt[0];

        __asm__ volatile("lidt %0" : : "m"(idtr));
}

/* ------------------------------------------------------------------ */
/* 8259 PIC                                                            */
/* ------------------------------------------------------------------ */

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

#define PIC_EOI   0x20

static void io_wait(void)
{
        /* 往未使用的端口写一次，给老式 PIC 一点时间 */
        arch_outb(0x80, 0);
}

void arch_pic_init(void)
{
        /* 重新编程：把 IRQ0..15 挪到 0x20..0x2F，避开 CPU 异常向量 */
        arch_outb(PIC1_CMD, 0x11); io_wait();
        arch_outb(PIC2_CMD, 0x11); io_wait();
        arch_outb(PIC1_DATA, 0x20); io_wait();   /* 主片偏移 0x20 */
        arch_outb(PIC2_DATA, 0x28); io_wait();   /* 从片偏移 0x28 */
        arch_outb(PIC1_DATA, 0x04); io_wait();   /* 从片挂在 IRQ2 */
        arch_outb(PIC2_DATA, 0x02); io_wait();
        arch_outb(PIC1_DATA, 0x01); io_wait();   /* 8086 模式 */
        arch_outb(PIC2_DATA, 0x01); io_wait();

        /*
         * 只放开 IRQ0（PIT）。其余全部屏蔽：还没有对应的驱动，
         * 放开只会收到无人处理的中断。
         */
        arch_outb(PIC1_DATA, 0xFE);
        arch_outb(PIC2_DATA, 0xFF);
}

/* ------------------------------------------------------------------ */
/* PIT                                                                 */
/* ------------------------------------------------------------------ */

#define PIT_CH0  0x40
#define PIT_CMD  0x43
#define PIT_BASE 1193182u

static volatile u64 tick_count;

void arch_pit_init(u32 hz)
{
        if (hz == 0)
                hz = 1;

        u32 divisor = PIT_BASE / hz;
        if (divisor == 0)
                divisor = 1;

        arch_outb(PIT_CMD, 0x36);                        /* 通道0，低高字节，模式3 */
        arch_outb(PIT_CH0, (u8)(divisor & 0xFFu));
        arch_outb(PIT_CH0, (u8)((divisor >> 8) & 0xFFu));
}

u64 arch_ticks(void)
{
        return tick_count;
}

u64 arch_kernel_now_ns(void)
{
        const u64 ns_per_tick = 1000000000ULL / 100u;

        if (tick_count > UINT64_MAX / ns_per_tick)
                return UINT64_MAX;
        return tick_count * ns_per_tick;
}

/* 中断风暴测试：直接重编 PIT；额定频率恢复也走同一条路。 */
void arch_timer_hz(u32 hz)
{
        arch_pit_init(hz);
}

void arch_irq_enable(void)
{
        __asm__ volatile("sti");
}

void arch_irq_disable(void)
{
        __asm__ volatile("cli");
}

/*
 * R1（K-01）：中断门在进入时清 IF，而上下文切换只是 jmp、不恢复它。
 * 用户上下文经系统调用或页故障退出后会带着 IF=0 回到主循环，
 * 定时器随之静默。这两兄弟让退出路径能显式恢复中断状态。
 */
uint64_t arch_int_state(void)
{
        u64 f;

        __asm__ volatile("pushfq\n\tpopq %0" : "=r"(f));
        return (f & 0x200ULL) ? 1u : 0u;
}

void arch_int_set(uint64_t on)
{
        if (on)
                arch_irq_enable();
        else
                arch_irq_disable();
}

/* ------------------------------------------------------------------ */
/* 派发                                                                */
/*                                                                    */
/* 由 isr.asm 的公共流程调用。异常一律停机并打印现场 —— 裸机下没有  */
/* 「恢复」可言，把现场留下比继续跑更有价值。                          */
/* ------------------------------------------------------------------ */

typedef struct {
        volatile bool armed;
        volatile bool seen;
        u64 error;
        u64 rip;
        u64 cr2;
        u64 resume;
        u64 observed_error;
        u64 observed_rip;
        u64 observed_cr2;
        u32 hits;
} expected_fault_t;

static expected_fault_t expected_fault;

void arch_fault_expect(u64 error, u64 rip, u64 cr2, u64 resume)
{
        expected_fault.armed = false;
        expected_fault.seen = false;
        expected_fault.error = error;
        expected_fault.rip = rip;
        expected_fault.cr2 = cr2;
        expected_fault.resume = resume;
        expected_fault.hits = 0;
        expected_fault.observed_error = 0;
        expected_fault.observed_rip = 0;
        expected_fault.observed_cr2 = 0;
        __asm__ volatile("" ::: "memory");
        expected_fault.armed = true;
}

bool arch_fault_result(u64 *error, u64 *rip, u64 *cr2)
{
        if (error != 0)
                *error = expected_fault.observed_error;
        if (rip != 0)
                *rip = expected_fault.observed_rip;
        if (cr2 != 0)
                *cr2 = expected_fault.observed_cr2;
        return expected_fault.seen && !expected_fault.armed;
}

/* C-02：用户上下文发生异常 → 受控终止，内核与其他上下文继续。 */
extern void kernel_ctx_exit(int status) __attribute__((noreturn));
extern kernel_ctx_t kernel_ctx_current(void);

void isr_dispatch(u64 vector, u64 error, u64 *saved_rip, u64 cr2)
{
        u64 cs = ((const u64 *)saved_rip)[1];   /* RIP 之後即 CS */

        if (vector < 32 && (cs & 3u) == 3) {
                /*
                 * R1（K-07）：故障归因记录。
                 * 「哪个上下文、什么故障、哪条指令、碰到哪个地址」
                 * 四项齐了才能判定责任方：前两项区分用户错误与内核
                 * 缺陷，后两项是复现与定位的依据。缺任何一项，
                 * 「用户错误」与「内核自己坏了」在日志里无法区分。
                 */
                arch_puts("\n!! user context fault — terminating the context\n");
                arch_puts("   ctx    = ");
                arch_putdec(kernel_ctx_current());
                arch_puts("\n   vector = ");
                arch_putdec(vector);
                arch_puts("\n   error  = 0x");
                arch_puthex32((u32)error);
                arch_puts("\n   rip    = 0x");
                arch_puthex64(*saved_rip);
                if (vector == 14) {
                        arch_puts("\n   cr2    = 0x");
                        arch_puthex64(cr2);
                }
                arch_puts("\n");
                /* 切换到内核地址空间与引导栈，不再回到故障上下文。 */
                kernel_ctx_exit(128 + (int)vector);
        }

        if (vector < 32 && (cs & 3u) != 3) {
                /*
                 * R1（K-07）：CPL0 异常是内核自身的缺陷，与用户错误
                 * 完全不同类。旧路径把它们和用户故障混在一起处理，
                 * 于是「内核写坏自己」会被记成一次普通的用户崩溃。
                 * 这里显式标记，停机前先把责任方写进日志。
                 */
                arch_puts("\n!! kernel-mode exception (not a user fault)\n");
                arch_puts("   ctx    = ");
                arch_putdec(kernel_ctx_current());
                arch_puts("   vector = ");
                arch_putdec(vector);
                arch_puts("   error  = 0x");
                arch_puthex32((u32)error);
                arch_puts("\n   rip    = 0x");
                arch_puthex64(*saved_rip);
                arch_puts("\n");
        }

        if (vector == 14 && expected_fault.armed) {
                expected_fault.observed_error = error;
                expected_fault.observed_rip = *saved_rip;
                expected_fault.observed_cr2 = cr2;

                if (error == expected_fault.error &&
                    *saved_rip == expected_fault.rip &&
                    cr2 == expected_fault.cr2) {
                        expected_fault.armed = false;
                        expected_fault.seen = true;
                        *saved_rip = expected_fault.resume;
                        return;
                }

                expected_fault.armed = false;
                arch_puts("\n!! expected #PF mismatch\n");
        }

        if (vector < 32) {
                arch_puts("\n!! CPU exception\n");
                arch_puts("   vector = ");
                arch_putdec(vector);
                arch_puts("\n   error  = 0x");
                arch_puthex32((u32)error);
                arch_puts("\n   rip    = 0x");
                arch_puthex64(*saved_rip);
                if (vector == 14) {
                        arch_puts("\n   cr2    = 0x");
                        arch_puthex64(cr2);
                }
                arch_puts("\n");

                for (;;)
                        __asm__ volatile("cli; hlt");
        }

        if (vector >= 32 && vector < 48) {
                u32 irq = (u32)(vector - 32);

                /* EOI 必须先于看门狗回调：回调可能因失控用户而**不返回**
                 * （经 kernel_ctx_exit 切回引导）。若先跳走再补 EOI，
                 * PIC 会一直停在 in-service 状态，后续定时器不再触发，
                 * 执行服务随后饿死。 */
                if (irq >= 8)
                        arch_outb(PIC2_CMD, PIC_EOI);
                arch_outb(PIC1_CMD, PIC_EOI);

                if (irq == 0) {
                        tick_count++;
                        /* R2：时间片切出；非抢占上下文由看门狗兜底。 */
                        kernel_ctx_user_tick((u64 *)saved_rip - 12);
                }
        }
}
