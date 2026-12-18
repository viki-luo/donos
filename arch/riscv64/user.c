/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * user.c — C-02 用户态隔离（riscv64，Sv39）
 *
 * 每个用户上下文一套私有三级页表：
 *   root[0] → 用户 mid（含 MMIO supervisor 大页 + 用户叶表分支）
 *   root[2] → 内核 mid（0x80000000+ 内核映射，supervisor）
 * 用户 VA：code @ 0x400000 U+RX，stack @ 0x401000 U+RW+NX。
 * 内核在 U 态陷入后仍可取指/访问内核与 MMIO（supervisor，S 态）。
 * sscratch 保存当前用户上下文内核栈顶（内核上下文为 0），见 traps.S。
 *
 * 发布与自检镜像都包含本文件。帧池有限（POOL_SLOTS），退出不回收
 * （FM-RESOURCE-LEAK-01 待后续 teardown 阶段）。
 */
#include "arch.h"
#include "../../kernel/include/user.h"
#include "../../kernel/include/context.h"

#include <stddef.h>

#define PTE_V 0x001ULL
#define PTE_R 0x002ULL
#define PTE_W 0x004ULL
#define PTE_X 0x008ULL
#define PTE_U 0x010ULL
#define PTE_A 0x040ULL
#define PTE_D 0x080ULL

#define SATP_SV39 8ULL

#define MMIO_UART_BASE  ((u64)BOARD_UART_BASE)
#define MMIO_PCIE_BASE  ((u64)BOARD_PCI_ECAM_BASE)
#define KERNEL_BASE     ((u64)BOARD_DRAM_BASE)

#define POOL_SLOTS 3
/*
 * root[2]（内核映射）与 root[0] 的载体页共享：root 一张，
 * 每槽只有用户 mid + 用户叶表两页。arch_ctx_enter 切换时改写
 * 共享 root[0] 指向该槽的 mid 并 sfence。
 */
static u64 sh_root[512] __attribute__((aligned(4096)));
static u64 pool_mid[POOL_SLOTS][512]  __attribute__((aligned(4096)));
static u64 pool_leaf[POOL_SLOTS][512] __attribute__((aligned(4096)));
static u8  pool_code[POOL_SLOTS][4096]  __attribute__((aligned(4096)));
static u8  pool_stack[POOL_SLOTS][4096] __attribute__((aligned(4096)));
static u8  slot_used[POOL_SLOTS];
static bool shared_built;

extern u64 *arch_mmu_mid_pt(void);
extern void user_enter_trampoline(void);

static u64 paddr(const void *p)
{
        return (u64)(uintptr_t)p;
}

static u64 leaf(u64 pa, u64 flags)
{
        return ((pa >> 12) << 10) | flags | PTE_A | PTE_D | PTE_V;
}

static u64 branch(u64 pa)
{
        return ((pa >> 12) << 10) | PTE_V;
}

/* 2 MiB 大页项：PPN 字段与 4 KiB 叶项相同，仅对齐要求不同。 */
static u64 megapage(u64 pa, u64 flags)
{
        return ((pa >> 12) << 10) | flags | PTE_A | PTE_D | PTE_V;
}

static void write_satp(u64 satp)
{
        __asm__ volatile(
                "csrw satp, %0\n\t"
                "sfence.vma zero, zero" : : "r"(satp) : "memory");
}

/*
 * 内核 satp 缓存：必须在第一次进入任何用户上下文之前调用一次
 * （kernel_ctx_switch 的首个内核上下文切换满足这一点），否则读到
 * 的是用户页表根，退出后引导上下文永远切不回内核页表——
 * arch_puts 访问 UART 会陷入 load fault 死循环。
 */
uint64_t arch_kernel_paging_root(void)
{
        static u64 saved_kernel_satp;

        if (saved_kernel_satp == 0)
                saved_kernel_satp = arch_satp();
        return saved_kernel_satp;
}

bool arch_on_kernel_paging_root(void)
{
        return arch_satp() == arch_kernel_paging_root();
}

/*
 * R2：专用陷入栈。
 *
 * 一切陷入（定时器、异常、U 态 ecall）都压帧在这块独立栈上，
 * 绝不压在「当前上下文的调用栈」—— boot_ctx.regs 保存着可恢复的
 * 内核续点（switch_to_preempted 的返回点），其帧位于 boot 调用栈
 * 中部；若 S 态陷入继续压在 boot 的当前 sp 下方，帧深足够时就会
 * 踩坏续点活帧 —— 实测正是第二次抢占跳回 boot 后无声挂死的根因。
 * sscratch 恒指陷入栈顶；被陷入者的原 sp 保存在帧尾（offset 240），
 * 由 sret 前的最后一条 ld 恢复。处理期间硬件清 SIE，不会嵌套。
 */
static u8 trap_stack[4096] __attribute__((aligned(16)));

static u64 trap_stack_top(void)
{
        return ((u64)(uintptr_t)trap_stack + sizeof trap_stack) & ~15ULL;
}

/* 陷入返回前由 traps.S 调用：sscratch 恒指专用陷入栈顶。 */
void arch_set_trap_stack(void)
{
        u64 top = trap_stack_top();

        __asm__ volatile("csrw sscratch, %0" : : "r"(top) : "memory");
}

static void shared_build(void)
{
        u64 *kmid;

        if (shared_built)
                return;
        kmid = arch_mmu_mid_pt();
        for (unsigned i = 0; i < 512; i++)
                sh_root[i] = 0;
        /* root[2]：内核 0x80000000+ 映射（supervisor），沿用内核 mid。 */
        sh_root[(KERNEL_BASE >> 30) & 0x1FFu] = branch(paddr(kmid));
        shared_built = true;
}

void arch_ctx_enter(kernel_context_t *next)
{
        if (next->paging_root) {
                unsigned slot = (unsigned)next->priv;

                /* 共享 root[0] 指向该槽的用户 mid；同值 satp 也要刷 TLB。 */
                shared_build();
                sh_root[0] = branch(paddr(pool_mid[slot - 1]));
                write_satp((SATP_SV39 << 60) | (paddr(sh_root) >> 12));
        } else {
                u64 root = arch_kernel_paging_root();

                if (root != arch_satp())
                        write_satp(root);
        }
        arch_set_trap_stack();
}

bool arch_user_ctx_setup(kernel_context_t *c)
{
        unsigned slot;
        u64 *mid, *leafpt;

        for (slot = 0; slot < POOL_SLOTS; slot++)
                if (!slot_used[slot])
                        break;
        if (slot == POOL_SLOTS)
                return false;

        shared_build();
        mid = pool_mid[slot];
        leafpt = pool_leaf[slot];
        for (unsigned i = 0; i < 512; i++) {
                mid[i] = 0;
                leafpt[i] = 0;
        }

        /*
         * R1（L-03）：复用前清零代码页与用户栈页。否则上一个占用者
         * 的指令和数据会被新上下文读到——那不是「新上下文」，那是
         * 把旧身份的内容继承给了新句柄。
         */
        for (unsigned k = 0; k < 4096; k++) {
                pool_code[slot][k] = 0;
                pool_stack[slot][k] = 0;
        }

        /*
         * 用户 mid：
         *   - MMIO 大页必须保留（无 PTE_U，U 态够不到；U 态异常的
         *     S 态处理程序跑在用户页表上，打印现场需要 UART）；
         *   - 用户叶表分支：VA 0x400000 落在 mid index 2。
         */
        mid[(MMIO_UART_BASE >> 21) & 0x1FFu] =
                megapage(MMIO_UART_BASE, PTE_R | PTE_W);
#if BOARD_HAS_PCI
        mid[(MMIO_PCIE_BASE >> 21) & 0x1FFu] =
                megapage(MMIO_PCIE_BASE, PTE_R | PTE_W);
#endif
        mid[(KERNEL_USER_CODE_VA >> 21) & 0x1FFu] = branch(paddr(leafpt));

        /* 用户代码 U+RX / 用户栈 U+RW。 */
        leafpt[0] = leaf(paddr(pool_code[slot]), PTE_R | PTE_X | PTE_U);
        leafpt[1] = leaf(paddr(pool_stack[slot]), PTE_R | PTE_W | PTE_U);

        slot_used[slot] = 1;

        c->priv = slot + 1;
        c->paging_root = (SATP_SV39 << 60) | (paddr(sh_root) >> 12);
        c->flags |= 0x1;

        /* 首次切入：rip = trampoline，s0 = user_rip，s1 = user_rsp。 */
        for (unsigned i = 0; i < 13; i++)
                c->regs.slot[i] = 0;
        c->regs.slot[1] = c->user_rip;   /* s0 */
        c->regs.slot[2] = c->user_rsp;   /* s1 */
        c->regs.sp = ((uint64_t)(uintptr_t)c->stack_base + c->stack_size) &
                     ~15ULL;
        c->regs.rip = (uint64_t)(uintptr_t)user_enter_trampoline;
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

/* R2：traps.S 已保存 x1/x3..x31 与原 sp；再记录 sepc/sstatus。 */
bool arch_user_save_preempt(kernel_context_t *c, const void *frame)
{
        const u64 *f = (const u64 *)frame;
        u64 sstatus, sepc;

        if (!c || !f)
                return false;
        __asm__ volatile("csrr %0, sstatus" : "=r"(sstatus));
        if (sstatus & 0x100ULL)
                return false;           /* 不是来自 U 态 */
        __asm__ volatile("csrr %0, sepc" : "=r"(sepc));

        for (unsigned i = 0; i < 31; i++)
                c->preempt[i] = f[i];
        c->preempt[31] = sepc;
        c->preempt[32] = sstatus;
        return true;
}
