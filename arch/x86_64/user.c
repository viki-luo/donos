/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * user.c — C-02 用户态隔离（x86_64）
 *
 * 每个用户上下文拥有一套私有页表（PML4→PDPT→PD→PT），映射两页：
 *   code @ KERNEL_USER_CODE_VA   U+RX（P|U，无 RW，NX=0）
 *   stack @ KERNEL_USER_STACK_VA U+RW+NX（P|RW|U|NX）
 * 内核恒等映射原样保留（内核页 U=0，用户态不可见）。所有内核表的
 * 低 1 GiB 直接复制；只有 PD[2]（覆盖 VA 4..6 MiB）被替换为私有 PT，
 * 用户 VA（4 MiB 起）落在这一格里。
 *
 * TSS 提供 CPL3→CPL0 的陷入栈（RSP0 = 当前用户上下文的内核栈顶），
 * 用户上下文经 iretq 进入 CPL3（见 context.asm 的 user_enter_trampoline）。
 *
 * 发布镜像与自检镜像都包含本文件：用户上下文机制是机制层，自检只是
 * 它的证据。私有的帧池数量有限（POOL_SLOTS），上下文退出后不回收
 * （FM-RESOURCE-LEAK-01 待 C-03/C-04 的 teardown）。
 */
#include "arch.h"
#include "../../kernel/include/user.h"
#include "../../kernel/include/context.h"

#include <stddef.h>

/* ---------------- TSS ---------------- */

/*
 * 64 位 TSS 的硬件布局是**紧凑**的：RSP0 在偏移 4（一个 u32 保留字段
 * 之后），不是自然对齐的偏移 8。若让编译器按 u64 对齐，RSP0 会落到
 * 偏移 8，CPU 从偏移 4 读到的是对齐填充（=0），于是 RSP0=0，CPL3→CPL0
 * 的陷入在往 0-8 的非规范地址压帧时 #SS→#DF→三重故障。必须 packed。
 */
typedef struct __attribute__((packed)) {
        u32 r0;
        u64 rsp0, rsp1, rsp2;
        u64 rsv0;
        u64 ist[7];
        u64 rsv1;
        u16 rsv2;
        u16 iopb;
} tss_t;

static tss_t tss;                     /* .bss，恒等映射，CPU 可直接读 */

extern u64 gdt64_tss[2];              /* boot.asm：GDT 中 TSS 描述符槽位 */
extern char stack_top[];              /* boot.asm：引导栈顶 */
extern void user_enter_trampoline(void);

static u64 saved_kernel_cr3;
static u64 boot_rsp0;
static bool tss_ready;

/*
 * R2：专用中断栈。全部 IDT 向量的 ist=1，陷入固定压帧在这里，
 * 绝不压在 boot 调用栈上 —— 否则深陷入帧会踩坏 boot_ctx.regs
 * 保存的可恢复续点帧（实测即第二次抢占后的无声挂死）。
 */
static u8 irq_stack[8192] __attribute__((aligned(16)));

static u64 irq_stack_top(void)
{
        return ((u64)(uintptr_t)irq_stack + sizeof irq_stack) & ~15ULL;
}

static u64 read_cr3(void)
{
        u64 v;

        __asm__ volatile("mov %%cr3, %0" : "=r"(v));
        return v;
}

static void write_cr3(u64 v)
{
        __asm__ volatile("mov %0, %%cr3" : : "r"(v) : "memory");
}

uint64_t arch_kernel_paging_root(void)
{
        if (saved_kernel_cr3 == 0)
                saved_kernel_cr3 = read_cr3();
        return saved_kernel_cr3;
}

bool arch_on_kernel_paging_root(void)
{
        return read_cr3() == saved_kernel_cr3;
}

static void gdt_fill_tss(u64 base, u32 limit)
{
        u64 lo, hi;

        lo = ((u64)limit)
             | (((u64)(base & 0xFFFFFFu)) << 16)
             | (((u64)0x89) << 40)                    /* P|DPL=0|TSS(64) */
             | ((((u64)limit >> 16) & 0xF) << 48)     /* flags nibble = 0 */
             | ((((u64)base >> 24) & 0xFFull) << 56);
        hi = base >> 32;
        gdt64_tss[0] = lo;
        gdt64_tss[1] = hi;
}

static void tss_init(void)
{
        if (tss_ready)
                return;
        tss.rsp0 = (u64)stack_top & ~15ULL;
        tss.rsp1 = 0;
        tss.rsp2 = 0;
        /*
         * R2：IST1 = 专用中断栈。全部 IDT 向量的 ist 字段为 1，
         * 陷入固定切换到这块栈 —— 绝不压在 boot 调用栈上，否则
         * 深陷入帧会踩坏 boot_ctx.regs 保存的可恢复续点帧
         * （实测即第二次抢占后的无声挂死）。
         */
        tss.ist[0] = irq_stack_top();
        tss.iopb = (u16)sizeof(tss);      /* 空 I/O 位图：不放行任何端口 */
        gdt_fill_tss((u64)(uintptr_t)&tss, (u32)(sizeof(tss) - 1));
        __asm__ volatile("ltr %0" : : "rm"((u16)0x28));
        boot_rsp0 = tss.rsp0;
        tss_ready = true;
}

/* 在武装 IDT（全部向量 ist=1）之前必须先就绪 IST1。 */
void arch_trap_stack_init(void)
{
        tss_init();
}

/* ---------------- 用户页表构造 ---------------- */

#define PTE_P   0x001ULL
#define PTE_RW  0x002ULL
#define PTE_US  0x004ULL
#define PTE_NX  (1ULL << 63)

#define PDE_PD_IDX  (KERNEL_USER_CODE_VA >> 21)   /* 用户 VA 落在哪一项 */

/*
 * 所有用户上下文共享同一份内核映射（pml4/pdpt/pd 从内核表复制一次），
 * 只有覆盖用户 VA 的 PD[PDE_PD_IDX] 每槽私有（指向各自的 4 KiB 叶表），
 * arch_ctx_enter 在切换用户上下文时改写这一项并重载 CR3。
 * 内核映射真正共享，TLB 行为与发布路径一致。
 */
#define POOL_SLOTS 3                            /* 同时存活的用户上下文上限 */

static u64 sh_pml4[512] __attribute__((aligned(4096)));
static u64 sh_pdpt[512] __attribute__((aligned(4096)));
static u64 sh_pd[512]   __attribute__((aligned(4096)));
static u64 pool_pt[POOL_SLOTS][512] __attribute__((aligned(4096)));
static u8  pool_code[POOL_SLOTS][4096]  __attribute__((aligned(4096)));
static u8  pool_stack[POOL_SLOTS][4096] __attribute__((aligned(4096)));
static u8  slot_used[POOL_SLOTS];
static bool shared_built;

/* 内核恒等映射的页表位置（boot.asm / mmu_enable.c 约定） */
#define KERNEL_PML4 ((const u64 *)0x70000)
#define KERNEL_PDPT ((const u64 *)0x71000)
#define KERNEL_PD   ((const u64 *)0x72000)

static void copy512(u64 *dst, const u64 *src)
{
        for (unsigned i = 0; i < 512; i++)
                dst[i] = src[i];
}

static void zeropage(u64 *p)
{
        for (unsigned i = 0; i < 512; i++)
                p[i] = 0;
}

static void *phys(void *p)
{
        return p;        /* 恒等映射：物理 == 虚拟（低 1 GiB） */
}

static void shared_build(void)
{
        if (shared_built)
                return;
        copy512(sh_pml4, KERNEL_PML4);
        copy512(sh_pdpt, KERNEL_PDPT);
        copy512(sh_pd,   KERNEL_PD);
        sh_pml4[0] = (u64)phys(sh_pdpt) | PTE_P | PTE_RW | PTE_US;
        sh_pdpt[0] = (u64)phys(sh_pd)   | PTE_P | PTE_RW | PTE_US;
        shared_built = true;
}

/* ---------------- 地址空间切换 ---------------- */

void arch_ctx_enter(kernel_context_t *next)
{
        uint64_t root;

        if (!tss_ready)
                tss_init();

        if (next->paging_root) {
                unsigned slot = (unsigned)next->priv;

                /* 换 PD[PDE_PD_IDX] 指向该槽的叶表并重载 CR3。
                 * priv 是 1 基槽位（与 arch_user_frame 一致），池数组是
                 * 0 基——必须 -1，否则 u1 会切进 u2 的页表（CI 上 u1
                 * 因此执行了 u2 的故障程序；0 基修正后各自命中自己的页）。 */
                shared_build();
                sh_pd[PDE_PD_IDX] = (u64)phys(pool_pt[slot - 1]) |
                                    PTE_P | PTE_RW | PTE_US;
                write_cr3((u64)(uintptr_t)phys(sh_pml4));
                /* 该用户上下文的陷入栈 = 它的内核栈顶 */
                tss.rsp0 = ((uint64_t)(uintptr_t)next->stack_base +
                            next->stack_size) & ~15ULL;
        } else {
                root = arch_kernel_paging_root();
                if (root != read_cr3())
                        write_cr3(root);
                tss.rsp0 = boot_rsp0;
        }
}

bool arch_user_ctx_setup(kernel_context_t *c)
{
        unsigned slot;
        u64 *pt;

        if (!tss_ready)
                tss_init();

        for (slot = 0; slot < POOL_SLOTS; slot++)
                if (!slot_used[slot])
                        break;
        if (slot == POOL_SLOTS)
                return false;

        shared_build();
        pt = pool_pt[slot];
        zeropage(pt);

        /*
         * R1（L-03）：复用前清零代码页与用户栈页。否则上一个占用者
         * 的指令和数据会被新上下文读到——那不是「新上下文」，那是
         * 把旧身份的内容继承给了新句柄。
         */
        for (unsigned k = 0; k < 4096; k++) {
                pool_code[slot][k] = 0;
                pool_stack[slot][k] = 0;
        }

        /* 用户代码页：可执行、不可写、用户可见 */
        pt[0] = ((u64)(uintptr_t)phys(pool_code[slot]) & ~0xFFFULL) |
                PTE_P | PTE_US;
        /* 用户栈页：可写、不可执行、用户可见 */
        pt[1] = ((u64)(uintptr_t)phys(pool_stack[slot]) & ~0xFFFULL) |
                PTE_P | PTE_RW | PTE_US | PTE_NX;

        slot_used[slot] = 1;

        c->priv = slot + 1;
        c->paging_root = (u64)(uintptr_t)phys(sh_pml4);
        c->flags |= 0x1;                    /* 与 KERNEL_CTX_F_USER 一致 */

        /* 首次切入：rip = trampoline，r12 = 用户 rip，r13 = 用户 rsp */
        {
                unsigned i;
                for (i = 0; i < 13; i++)
                        c->regs.slot[i] = 0;
                c->regs.slot[2] = c->user_rip;   /* r12 */
                c->regs.slot[3] = c->user_rsp;   /* r13 */
                c->regs.sp =
                        ((uint64_t)(uintptr_t)c->stack_base + c->stack_size) &
                        ~15ULL;
                c->regs.rip = (uint64_t)(uintptr_t)user_enter_trampoline;
        }
        return true;
}

void *arch_user_frame(unsigned slot, unsigned which)
{
        if (slot == 0 || slot > POOL_SLOTS || slot > KERNEL_CONTEXT_MAX)
                return 0;
        return which == 0 ? (void *)pool_code[slot - 1]
                          : (void *)pool_stack[slot - 1];
}

/*
 * R1（L-02）：退出路径回收槽位。只发生在上下文已标记 EXITED、
 * CPU 已切回之后，因此此时没有任何执行流还在用这一槽的页表或帧。
 */
void arch_user_ctx_free(kernel_context_t *c)
{
        unsigned slot;

        if (!c || c->priv == 0)
                return;
        slot = (unsigned)c->priv - 1;
        if (slot < POOL_SLOTS)
                slot_used[slot] = 0;
}

/*
 * R2：复制 isr_common 的完整用户中断帧。负下标是进入 C 之前
 * 额外保存的五个非易失寄存器；现有 saved-RIP 偏移保持不变。
 */
bool arch_user_save_preempt(kernel_context_t *c, const void *frame)
{
        const u64 *f = (const u64 *)frame;

        if (!c || !f || (f[13] & 3u) != 3)
                return false;

        c->preempt[0] = f[9];       /* rax */
        c->preempt[1] = f[-1];      /* rbx */
        c->preempt[2] = f[8];       /* rcx */
        c->preempt[3] = f[7];       /* rdx */
        c->preempt[4] = f[6];       /* rsi */
        c->preempt[5] = f[5];       /* rdi */
        c->preempt[6] = f[-2];      /* rbp */
        c->preempt[7] = f[15];      /* user rsp */
        c->preempt[8] = f[4];       /* r8 */
        c->preempt[9] = f[3];       /* r9 */
        c->preempt[10] = f[2];      /* r10 */
        c->preempt[11] = f[1];      /* r11 */
        c->preempt[12] = f[0];      /* r12 */
        c->preempt[13] = f[-3];     /* r13 */
        c->preempt[14] = f[-4];     /* r14 */
        c->preempt[15] = f[-5];     /* r15 */
        c->preempt[16] = f[12];     /* rip */
        c->preempt[17] = f[14];     /* rflags */
        c->preempt[18] = f[13];     /* cs */
        c->preempt[19] = f[16];     /* ss */
        return true;
}