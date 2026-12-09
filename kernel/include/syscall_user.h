/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/syscall_user.h — 从「调用者」视角触发系统调用的最小封装
 *
 * 自检用：验证 ABI 寄存器约定（保留寄存器不变、返回值落 RAX/a0）。
 * 这不是用户态库；C-02 用户态隔离之前的所有调用都来自内核态。
 */
#ifndef DONOS_KERNEL_SYSCALL_USER_H
#define DONOS_KERNEL_SYSCALL_USER_H

#include <stdint.h>

#if defined(__x86_64__)
/*
 * int 0x80：调用号 RAX，参数 RDI/RSI/RDX/RCX/R8/R9。
 * 显式列出 rbx/rbp/r12..r15 为 clobber 以外的保留寄存器，
 * 并在调用前后由调用者比对——编译器不知道 int 0x80 的副作用，
 * 所以用 memory barrier 阻止它把寄存器值缓存在栈外。
 */
static inline int64_t syscall0(uint64_t nr)
{
        int64_t ret;
        register uint64_t r8 __asm__("r8") = 0;
        register uint64_t r9 __asm__("r9") = 0;
        /* ABI：未使用的参数寄存器必须为 0。 */
        __asm__ volatile("int $0x80"
                         : "=a"(ret)
                         : "a"(nr), "D"(0), "S"(0), "d"(0), "c"(0),
                           "r"(r8), "r"(r9)
                         : "r11", "memory");
        return ret;
}

static inline int64_t syscall1(uint64_t nr, uint64_t a1)
{
        int64_t ret;
        register uint64_t r8 __asm__("r8") = 0;
        register uint64_t r9 __asm__("r9") = 0;
        __asm__ volatile("int $0x80"
                         : "=a"(ret)
                         : "a"(nr), "D"(a1), "S"(0), "d"(0), "c"(0),
                           "r"(r8), "r"(r9)
                         : "r11", "memory");
        return ret;
}

static inline int64_t syscall6(uint64_t nr, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5,
                               uint64_t a6)
{
        int64_t ret;
        register uint64_t r8 __asm__("r8") = a5;
        register uint64_t r9 __asm__("r9") = a6;
        __asm__ volatile("int $0x80"
                         : "=a"(ret)
                         : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "c"(a4),
                           "r"(r8), "r"(r9)
                         : "r11", "memory");
        return ret;
}
#elif defined(__riscv)
/*
 * ecall：调用号 a7，参数 a0..a5，返回值 a0。
 * C-01 阶段从 S 态发起（scause 9）；U 态 ecall 属于 C-02。
 */
static inline int64_t syscall0(uint64_t nr)
{
        register int64_t a0 __asm__("a0") = 0;   /* 未使用参数必须为 0 */
        register uint64_t a7 __asm__("a7") = nr;
        __asm__ volatile("ecall"
                         : "+r"(a0)
                         : "r"(a7)
                         : "memory");
        return a0;
}

static inline int64_t syscall1(uint64_t nr, uint64_t a1)
{
        register int64_t a0 __asm__("a0") = (int64_t)a1;
        register uint64_t a7 __asm__("a7") = nr;
        __asm__ volatile("ecall"
                         : "+r"(a0)
                         : "r"(a7)
                         : "memory");
        return a0;
}

static inline int64_t syscall6(uint64_t nr, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5,
                               uint64_t a6)
{
        register int64_t a0 __asm__("a0") = (int64_t)a1;
        register uint64_t a1r __asm__("a1") = a2;
        register uint64_t a2r __asm__("a2") = a3;
        register uint64_t a3r __asm__("a3") = a4;
        register uint64_t a4r __asm__("a4") = a5;
        register uint64_t a5r __asm__("a5") = a6;
        register uint64_t a7 __asm__("a7") = nr;
        __asm__ volatile("ecall"
                         : "+r"(a0)
                         : "r"(a1r), "r"(a2r), "r"(a3r), "r"(a4r),
                           "r"(a5r), "r"(a7)
                         : "memory");
        (void)a1r; (void)a2r; (void)a3r; (void)a4r; (void)a5r;
        return a0;
}
#else
#error unsupported architecture
#endif

#endif
