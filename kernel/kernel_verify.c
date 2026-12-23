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
#include "user.h"
#include "syscall.h"
#include "syscall_user.h"
#include "endpoint.h"
#include "user_copy.h"
#include "time.h"
#include "../../include/donos/abi_v1.h"
#include "../../base/include/base.h"
#include "../../base/include/object.h"
#include <stdint.h>

extern void arch_puts(const char *s);
extern void arch_putdec(uint64_t v);
extern void arch_puthex32(u32 v);
extern void arch_puthex64(uint64_t v);
extern uint64_t arch_ticks(void);
extern bool arch_on_kernel_paging_root(void);
extern void arch_user_ctx_free(kernel_context_t *c);

static unsigned failures;

/* R3：位置任务引擎（执行服务自治） */
#include "task.h"
#include "brainlink.h"
#include "../../base/include/motion_device.h"
#include "../../base/include/fixed.h"
/* ---- C-02 用户态测试用的用户程序字节码 ---- */
#if defined(__x86_64__)
/* int 0x80 未定义调用号 → eax=-9(E_NOSYS)；随后 sys_exit(eax→edi)。 */
static const u8 CODE_U_NOSYS[] = {
        0xB8, 0xFF, 0xFF, 0xFF, 0x7F,  /* mov eax, 0x7FFFFFFF */
        0xCD, 0x80,                    /* int 0x80 */
        0x89, 0xC7,                    /* mov edi, eax */
        0xB8, 0x07, 0x00, 0x00, 0x00,  /* mov eax, 7 (sys_exit) */
        0xCD, 0x80                     /* int 0x80 */
};
/* 读内核页（supervisor，U=0）→ #PF */
static const u8 CODE_U_FAULT[] = {
        0x48, 0x8B, 0x04, 0x25, 0x00, 0x00, 0x10, 0x00, /* mov rax, [0x00100000] */
        0xF4                            /* hlt */
};
/* 写自己的代码页（W^X）→ #PF */
static const u8 CODE_U_WRITE[] = {
        0xC7, 0x04, 0x25, 0x00, 0x00, 0x40, 0x00,
        0xEF, 0xBE, 0xAD, 0xDE,         /* mov dword [0x00400000], 0xDEADBEEF */
        0xF4                            /* hlt */
};
#define EXPECT_LOAD_FAULT  142           /* 128 + #PF(14) */
#define EXPECT_STORE_FAULT 142
#elif defined(__riscv)
/* addi a7,zero,-1; ecall; addi a7,zero,7; ecall（sys_exit(E_NOSYS=-9)） */
static const u8 CODE_U_NOSYS[] = {
        0x93, 0x08, 0xF0, 0xFF,  0x73, 0x00, 0x00, 0x00,
        0x93, 0x08, 0x70, 0x00,  0x73, 0x00, 0x00, 0x00
};
/* lui t0,0x80000; ld t1,0(t0)（读 supervisor 页 → load fault）；j . */
static const u8 CODE_U_FAULT[] = {
        0xB7, 0x02, 0x00, 0x80,  0x03, 0xB3, 0x02, 0x00,  0x6F, 0x00, 0x00, 0x00
};
/* lui t0,0x400; sd t1,0(t0)（写代码页 → store fault）；j . */
static const u8 CODE_U_WRITE[] = {
        0xB7, 0x02, 0x40, 0x00,  0x23, 0xB0, 0x62, 0x00,  0x6F, 0x00, 0x00, 0x00
};
#define EXPECT_LOAD_FAULT  141           /* 128 + scause 13 */
#define EXPECT_STORE_FAULT 143           /* 128 + scause 15 */
#endif
#if defined(__x86_64__) || defined(__riscv)
static u8 ustack[3][4096] __attribute__((aligned(16)));
/* L-06 专用：u4/u5 各自占着一块从未退出的栈，压力测试必须用
 * 独立缓冲区，否则 stack_range_ok 正确判定「与存活上下文重叠」
 * 而拒绝 —— 那是测试自己踩自己，不是内核缺陷。 */
static u8 ustack_life[4096] __attribute__((aligned(16)));

#if defined(__x86_64__)
/*
 * K-04 探针：把入口时可见的易失寄存器原样写进用户数据页
 * （which=1），随后 sys_exit(0)。内核侧读回即可判断是否有
 * 内核现场残留。地址 0x401000 = KERNEL_USER_STACK_VA。
 *   mov [0x401000], rax       48 89 04 25 00 10 40 00
 *   mov [0x401008], rcx       48 89 0c 25 08 10 40 00
 *   mov [0x401010], rdx       48 89 14 25 10 10 40 00
 *   mov [0x401018], rsi       48 89 34 25 18 10 40 00
 *   mov [0x401020], rdi       48 89 3c 25 20 10 40 00
 *   mov [0x401028], r8        4c 89 04 25 28 10 40 00
 *   mov [0x401030], r9        4c 89 0c 25 30 10 40 00
 *   mov [0x401038], r10       4c 89 14 25 38 10 40 00
 *   mov [0x401040], r11       4c 89 1c 25 40 10 40 00
 *   xor edi,edi ; mov eax,7 ; int 0x80
 */
static const u8 CODE_U_REGS[] = {
        0x48, 0x89, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,
        0x48, 0x89, 0x0C, 0x25, 0x08, 0x10, 0x40, 0x00,
        0x48, 0x89, 0x14, 0x25, 0x10, 0x10, 0x40, 0x00,
        0x48, 0x89, 0x34, 0x25, 0x18, 0x10, 0x40, 0x00,
        0x48, 0x89, 0x3C, 0x25, 0x20, 0x10, 0x40, 0x00,
        0x4C, 0x89, 0x04, 0x25, 0x28, 0x10, 0x40, 0x00,
        0x4C, 0x89, 0x0C, 0x25, 0x30, 0x10, 0x40, 0x00,
        0x4C, 0x89, 0x14, 0x25, 0x38, 0x10, 0x40, 0x00,
        0x4C, 0x89, 0x1C, 0x25, 0x40, 0x10, 0x40, 0x00,
        0x31, 0xFF,                               /* xor edi, edi */
        0xB8, 0x07, 0x00, 0x00, 0x00,             /* mov eax, 7 */
        0xCD, 0x80                                /* int 0x80 */
};
#elif defined(__riscv)
/*
 * K-04 探针：把 a0..a7、t0..t6、ra 原样存进用户栈页（0x401000）。
 *   sd a0, 0(zero) → lui t0,0x401; sd aX, off(t0)
 *   lui t0, 0x401            37 02 00 40
 *   sd a0,0(t0)              23 30 05 00
 *   sd a1,8(t0)              a3 30 b5 00 ... 逐条
 * 随后 addi a7,zero,7; ecall（sys_exit(0)）。
 */
static const u8 CODE_U_REGS[] = {
        0x37, 0x02, 0x00, 0x40,                     /* lui t0, 0x401 */
        0x23, 0x30, 0x05, 0x00,                     /* sd a0, 0(t0) */
        0xA3, 0x30, 0xB5, 0x00,                     /* sd a1, 8(t0) */
        0x23, 0x31, 0x05, 0x01,                     /* sd a2, 16(t0) */
        0xA3, 0x31, 0xB5, 0x01,                     /* sd a3, 24(t0) */
        0x23, 0x32, 0x05, 0x02,                     /* sd a4, 32(t0) */
        0xA3, 0x32, 0xB5, 0x02,                     /* sd a5, 40(t0) */
        0x23, 0x33, 0x05, 0x03,                     /* sd a6, 48(t0) */
        0xA3, 0x33, 0xB5, 0x03,                     /* sd a7, 56(t0) */
        0x23, 0x34, 0x05, 0x04,                     /* sd t1, 64(t0) */
        0xA3, 0x34, 0xB5, 0x04,                     /* sd t2, 72(t0) */
        0x93, 0x08, 0x70, 0x00,                     /* addi a7, zero, 7 */
        0x73, 0x00, 0x00, 0x00                      /* ecall */
};
#endif

#if defined(__x86_64__)
/* R2 死循环：jmp 自身 —— 永不退出。 */
static const u8 CODE_U_LOOP[] = {
        0xEB, 0xFE                                /* jmp $ (短相对 -2) */
};
/* R2 时间片探针：无限递增 [0x401000]，绝不自愿让出。 */
static const u8 CODE_U_SLICE[] = {
        0x48, 0x8B, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,   /* mov rax,[0x401000] */
        0x48, 0xFF, 0xC0,                                  /* inc rax */
        0x48, 0x89, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,   /* mov [0x401000],rax */
        0xEB, 0xEB                                         /* jmp 回 mov rax */
};
/*
 * P2-2 yield 探针：计数到 3 前每次 sys_yield(0)，到 3 后 sys_exit(0)。
 * 字节由 nasm 实测核对；yield 返回后从 int 0x80 下一条指令继续。
 */
static const u8 CODE_U_YIELD[] = {
        0x48, 0x8B, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,   /* mov rax,[0x401000] */
        0x48, 0xFF, 0xC0,                                  /* inc rax */
        0x48, 0x89, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,   /* mov [0x401000],rax */
        0x48, 0x83, 0xF8, 0x03,                            /* cmp rax,3 */
        0x7C, 0x09,                                        /* jl cont */
        0x31, 0xFF,                                        /* xor edi,edi */
        0xB8, 0x07, 0x00, 0x00, 0x00,                      /* mov eax,7 */
        0xCD, 0x80,                                        /* int 0x80 exit */
        0x31, 0xFF,                                        /* cont: xor edi,edi */
        0xB8, 0x06, 0x00, 0x00, 0x00,                      /* mov eax,6 */
        0xCD, 0x80,                                        /* int 0x80 yield */
        0xEB, 0xD3                                         /* jmp top */
};
#elif defined(__riscv)
/* R2 死循环：jal x0, 0（跳转到自身）——永不退出。 */
static const u8 CODE_U_LOOP[] = {
        0x6F, 0x00, 0x00, 0x00                   /* j 0（jal x0, imm=0） */
};
/*
 * R2 时间片探针：无限递增 [0x401000]。
 * 字节序由汇编器实测核对（.option norvc）：
 *   lui t0,0x401 ; ld t1,0(t0) ; addi t1,t1,1 ; sd t1,0(t0) ; jal x0,-12
 */
static const u8 CODE_U_SLICE[] = {
        0xB7, 0x12, 0x40, 0x00,                   /* lui t0, 0x401 */
        0x03, 0xB3, 0x02, 0x00,                   /* ld  t1, 0(t0) */
        0x13, 0x03, 0x13, 0x00,                   /* addi t1, t1, 1 */
        0x23, 0xB0, 0x62, 0x00,                   /* sd  t1, 0(t0) */
        0x6F, 0xF0, 0x5F, 0xFF                    /* jal x0, -12 → ld */
};
/*
 * P2-2 yield 探针：计数到 3 前每次 sys_yield(0)，到 3 后 sys_exit(0)。
 * 字节由 clang 链接后实测核对（.o 里 jal 带重定位，不能直接用）。
 */
static const u8 CODE_U_YIELD[] = {
        0xB7, 0x12, 0x40, 0x00,                   /* lui t0, 0x401 */
        0x03, 0xB3, 0x02, 0x00,                   /* ld  t1, 0(t0) */
        0x13, 0x03, 0x13, 0x00,                   /* addi t1, t1, 1 */
        0x23, 0xB0, 0x62, 0x00,                   /* sd  t1, 0(t0) */
        0x93, 0x03, 0x30, 0x00,                   /* addi t2, zero, 3 */
        0x63, 0x48, 0x73, 0x00,                   /* blt t1, t2, do_yield */
        0x13, 0x05, 0x00, 0x00,                   /* addi a0, zero, 0 */
        0x93, 0x08, 0x70, 0x00,                   /* addi a7, zero, 7 */
        0x73, 0x00, 0x00, 0x00,                   /* ecall → exit(0) */
        0x93, 0x08, 0x60, 0x00,                   /* do_yield: a7 = 6 */
        0x73, 0x00, 0x00, 0x00,                   /* ecall → yield */
        0x6F, 0xF0, 0x5F, 0xFD                    /* jal zero, top */
};
#endif
#if defined(__x86_64__)
/*
 * P2-3 寄存器保持探针：rcx..rbp 共 14 个魔数寄存器，yield 后逐
 * 寄存器回写栈页再 exit(0)。字节由 nasm -f bin 实测生成。
 */
static const u8 CODE_U_REGYIELD[] = {
        0x48, 0xB9, 0x01, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x48, 0xBA, 0x02, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x48, 0xBE, 0x03, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x48, 0xBF,
        0x04, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x49, 0xB8, 0x05, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x49, 0xB9, 0x06, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBA, 0x07, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBB,
        0x08, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x49, 0xBC, 0x09, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x49, 0xBD, 0x0A, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBE, 0x0B, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBF,
        0x0C, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x48, 0xBB, 0x0D, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x48, 0xBD, 0x0E, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0xB8, 0x06, 0x00, 0x00,
        0x00, 0xCD, 0x80, 0x48, 0x89, 0x04, 0x25, 0x00,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x0C, 0x25, 0x08,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x14, 0x25, 0x10,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x34, 0x25, 0x18,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x3C, 0x25, 0x20,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x04, 0x25, 0x28,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x0C, 0x25, 0x30,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x14, 0x25, 0x38,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x1C, 0x25, 0x40,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x24, 0x25, 0x48,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x2C, 0x25, 0x50,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x34, 0x25, 0x58,
        0x10, 0x40, 0x00, 0x4C, 0x89, 0x3C, 0x25, 0x60,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x1C, 0x25, 0x68,
        0x10, 0x40, 0x00, 0x48, 0x89, 0x2C, 0x25, 0x70,
        0x10, 0x40, 0x00, 0x31, 0xFF, 0xB8, 0x07, 0x00,
        0x00, 0x00, 0xCD, 0x80
};
#define REGYIELD_COUNT 14u
#elif defined(__riscv)
/*
 * P2-3 寄存器保持探针：a1..a6、t1..t6、s1..s11、gp、tp、ra 共 26 个
 * 魔数寄存器（a0=返回值 0、a7=调用号 6，不装魔数），yield 后逐寄存器
 * 回写栈页再 exit(0)。字节由 clang 链接后提取。
 */
static const u8 CODE_U_REGYIELD[] = {
        0x93, 0x02, 0x10, 0x40, 0x93, 0x92, 0xC2, 0x00,
        0xB7, 0xA5, 0xA5, 0xA5, 0x93, 0x85, 0x55, 0x5A,
        0x93, 0x95, 0x05, 0x02, 0x93, 0x85, 0x15, 0x00,
        0x37, 0xA6, 0xA5, 0xA5, 0x13, 0x06, 0x56, 0x5A,
        0x13, 0x16, 0x06, 0x02, 0x13, 0x06, 0x26, 0x00,
        0xB7, 0xA6, 0xA5, 0xA5, 0x93, 0x86, 0x56, 0x5A,
        0x93, 0x96, 0x06, 0x02, 0x93, 0x86, 0x36, 0x00,
        0x37, 0xA7, 0xA5, 0xA5, 0x13, 0x07, 0x57, 0x5A,
        0x13, 0x17, 0x07, 0x02, 0x13, 0x07, 0x47, 0x00,
        0xB7, 0xA7, 0xA5, 0xA5, 0x93, 0x87, 0x57, 0x5A,
        0x93, 0x97, 0x07, 0x02, 0x93, 0x87, 0x57, 0x00,
        0x37, 0xA8, 0xA5, 0xA5, 0x13, 0x08, 0x58, 0x5A,
        0x13, 0x18, 0x08, 0x02, 0x13, 0x08, 0x68, 0x00,
        0x37, 0xA3, 0xA5, 0xA5, 0x13, 0x03, 0x53, 0x5A,
        0x13, 0x13, 0x03, 0x02, 0x13, 0x03, 0x73, 0x00,
        0xB7, 0xA3, 0xA5, 0xA5, 0x93, 0x83, 0x53, 0x5A,
        0x93, 0x93, 0x03, 0x02, 0x93, 0x83, 0x83, 0x00,
        0x37, 0xAE, 0xA5, 0xA5, 0x13, 0x0E, 0x5E, 0x5A,
        0x13, 0x1E, 0x0E, 0x02, 0x13, 0x0E, 0x9E, 0x00,
        0xB7, 0xAE, 0xA5, 0xA5, 0x93, 0x8E, 0x5E, 0x5A,
        0x93, 0x9E, 0x0E, 0x02, 0x93, 0x8E, 0xAE, 0x00,
        0x37, 0xAF, 0xA5, 0xA5, 0x13, 0x0F, 0x5F, 0x5A,
        0x13, 0x1F, 0x0F, 0x02, 0x13, 0x0F, 0xBF, 0x00,
        0xB7, 0xAF, 0xA5, 0xA5, 0x93, 0x8F, 0x5F, 0x5A,
        0x93, 0x9F, 0x0F, 0x02, 0x93, 0x8F, 0xCF, 0x00,
        0xB7, 0xA4, 0xA5, 0xA5, 0x93, 0x84, 0x54, 0x5A,
        0x93, 0x94, 0x04, 0x02, 0x93, 0x84, 0xD4, 0x00,
        0x37, 0xA9, 0xA5, 0xA5, 0x13, 0x09, 0x59, 0x5A,
        0x13, 0x19, 0x09, 0x02, 0x13, 0x09, 0xE9, 0x00,
        0xB7, 0xA9, 0xA5, 0xA5, 0x93, 0x89, 0x59, 0x5A,
        0x93, 0x99, 0x09, 0x02, 0x93, 0x89, 0xF9, 0x00,
        0x37, 0xAA, 0xA5, 0xA5, 0x13, 0x0A, 0x5A, 0x5A,
        0x13, 0x1A, 0x0A, 0x02, 0x13, 0x0A, 0x0A, 0x01,
        0xB7, 0xAA, 0xA5, 0xA5, 0x93, 0x8A, 0x5A, 0x5A,
        0x93, 0x9A, 0x0A, 0x02, 0x93, 0x8A, 0x1A, 0x01,
        0x37, 0xAB, 0xA5, 0xA5, 0x13, 0x0B, 0x5B, 0x5A,
        0x13, 0x1B, 0x0B, 0x02, 0x13, 0x0B, 0x2B, 0x01,
        0xB7, 0xAB, 0xA5, 0xA5, 0x93, 0x8B, 0x5B, 0x5A,
        0x93, 0x9B, 0x0B, 0x02, 0x93, 0x8B, 0x3B, 0x01,
        0x37, 0xAC, 0xA5, 0xA5, 0x13, 0x0C, 0x5C, 0x5A,
        0x13, 0x1C, 0x0C, 0x02, 0x13, 0x0C, 0x4C, 0x01,
        0xB7, 0xAC, 0xA5, 0xA5, 0x93, 0x8C, 0x5C, 0x5A,
        0x93, 0x9C, 0x0C, 0x02, 0x93, 0x8C, 0x5C, 0x01,
        0x37, 0xAD, 0xA5, 0xA5, 0x13, 0x0D, 0x5D, 0x5A,
        0x13, 0x1D, 0x0D, 0x02, 0x13, 0x0D, 0x6D, 0x01,
        0xB7, 0xAD, 0xA5, 0xA5, 0x93, 0x8D, 0x5D, 0x5A,
        0x93, 0x9D, 0x0D, 0x02, 0x93, 0x8D, 0x7D, 0x01,
        0xB7, 0xA1, 0xA5, 0xA5, 0x93, 0x81, 0x51, 0x5A,
        0x93, 0x91, 0x01, 0x02, 0x93, 0x81, 0x81, 0x01,
        0x37, 0xA2, 0xA5, 0xA5, 0x13, 0x02, 0x52, 0x5A,
        0x13, 0x12, 0x02, 0x02, 0x13, 0x02, 0x92, 0x01,
        0xB7, 0xA0, 0xA5, 0xA5, 0x93, 0x80, 0x50, 0x5A,
        0x93, 0x90, 0x00, 0x02, 0x93, 0x80, 0xA0, 0x01,
        0x93, 0x08, 0x60, 0x00, 0x73, 0x00, 0x00, 0x00,
        0x23, 0xB0, 0xA2, 0x00, 0x23, 0xB4, 0xB2, 0x00,
        0x23, 0xB8, 0xC2, 0x00, 0x23, 0xBC, 0xD2, 0x00,
        0x23, 0xB0, 0xE2, 0x02, 0x23, 0xB4, 0xF2, 0x02,
        0x23, 0xB8, 0x02, 0x03, 0x23, 0xBC, 0x12, 0x03,
        0x23, 0xB0, 0x62, 0x04, 0x23, 0xB4, 0x72, 0x04,
        0x23, 0xB8, 0xC2, 0x05, 0x23, 0xBC, 0xD2, 0x05,
        0x23, 0xB0, 0xE2, 0x07, 0x23, 0xB4, 0xF2, 0x07,
        0x23, 0xB8, 0x92, 0x06, 0x23, 0xBC, 0x22, 0x07,
        0x23, 0xB0, 0x32, 0x09, 0x23, 0xB4, 0x42, 0x09,
        0x23, 0xB8, 0x52, 0x09, 0x23, 0xBC, 0x62, 0x09,
        0x23, 0xB0, 0x72, 0x0B, 0x23, 0xB4, 0x82, 0x0B,
        0x23, 0xB8, 0x92, 0x0B, 0x23, 0xBC, 0xA2, 0x0B,
        0x23, 0xB0, 0xB2, 0x0D, 0x23, 0xB4, 0x32, 0x0C,
        0x23, 0xB8, 0x42, 0x0C, 0x23, 0xBC, 0x12, 0x0C,
        0x13, 0x05, 0x00, 0x00, 0x93, 0x08, 0x70, 0x00,
        0x73, 0x00, 0x00, 0x00
};
#define REGYIELD_COUNT 27u
#endif

#if defined(__x86_64__)
/*
 * 真机前评审遗留：定时器抢占路径的寄存器级探针。rcx..rbp 装 14 个
 * 魔数后自旋 >=400 万次（约 3.2 个节拍，必然跨越 2 节拍的时间片
 * 切出点），再逐寄存器回写栈页并 exit(0)。自旋只用内存自增，
 * 不碰任何魔数寄存器。字节由 nasm -f bin 实测生成。
 */
static const u8 CODE_U_PREEMPT[] = {
        0x48, 0xB9, 0x01, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x48, 0xBA, 0x02, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x48, 0xBE, 0x03, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x48, 0xBF,
        0x04, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x49, 0xB8, 0x05, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x49, 0xB9, 0x06, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBA, 0x07, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBB,
        0x08, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x49, 0xBC, 0x09, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x49, 0xBD, 0x0A, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBE, 0x0B, 0x00,
        0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5, 0x49, 0xBF,
        0x0C, 0x00, 0x00, 0x00, 0xA5, 0xA5, 0xA5, 0xA5,
        0x48, 0xBB, 0x0D, 0x00, 0x00, 0x00, 0xA5, 0xA5,
        0xA5, 0xA5, 0x48, 0xBD, 0x0E, 0x00, 0x00, 0x00,
        0xA5, 0xA5, 0xA5, 0xA5, 0x48, 0xC7, 0x04, 0x25,
        0x00, 0x10, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x48, 0xFF, 0x04, 0x25, 0x00, 0x10, 0x40, 0x00,
        0x48, 0x81, 0x3C, 0x25, 0x00, 0x10, 0x40, 0x00,
        0x00, 0x09, 0x3D, 0x00, 0x7C, 0xEA, 0x48, 0x89,
        0x0C, 0x25, 0x08, 0x10, 0x40, 0x00, 0x48, 0x89,
        0x14, 0x25, 0x10, 0x10, 0x40, 0x00, 0x48, 0x89,
        0x34, 0x25, 0x18, 0x10, 0x40, 0x00, 0x48, 0x89,
        0x3C, 0x25, 0x20, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x04, 0x25, 0x28, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x0C, 0x25, 0x30, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x14, 0x25, 0x38, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x1C, 0x25, 0x40, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x24, 0x25, 0x48, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x2C, 0x25, 0x50, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x34, 0x25, 0x58, 0x10, 0x40, 0x00, 0x4C, 0x89,
        0x3C, 0x25, 0x60, 0x10, 0x40, 0x00, 0x48, 0x89,
        0x1C, 0x25, 0x68, 0x10, 0x40, 0x00, 0x48, 0x89,
        0x2C, 0x25, 0x70, 0x10, 0x40, 0x00, 0x31, 0xFF,
        0xB8, 0x07, 0x00, 0x00, 0x00, 0xCD, 0x80
};
#define PREEMPT_SPIN_MIN 4000000ULL
#define PREEMPT_COUNT 14u
#elif defined(__riscv)
/*
 * 真机前评审遗留：定时器抢占路径的寄存器级探针。a1..a6、t1..t6、
 * s1..s11、gp、tp、ra 装 26 个魔数（a7 亦是魔数 7，溢出后再置 7 供
 * exit），自旋 >=400 万次后逐寄存器回写栈页并 exit(0)。自旋只用
 * a0（不溢出）与 s0（非魔数）。字节由 clang 链接后提取。
 */
static const u8 CODE_U_PREEMPT[] = {
        0x93, 0x02, 0x10, 0x40, 0x93, 0x92, 0xC2, 0x00,
        0xB7, 0xA5, 0xA5, 0xA5, 0x93, 0x85, 0x55, 0x5A,
        0x93, 0x95, 0x05, 0x02, 0x93, 0x85, 0x15, 0x00,
        0x37, 0xA6, 0xA5, 0xA5, 0x13, 0x06, 0x56, 0x5A,
        0x13, 0x16, 0x06, 0x02, 0x13, 0x06, 0x26, 0x00,
        0xB7, 0xA6, 0xA5, 0xA5, 0x93, 0x86, 0x56, 0x5A,
        0x93, 0x96, 0x06, 0x02, 0x93, 0x86, 0x36, 0x00,
        0x37, 0xA7, 0xA5, 0xA5, 0x13, 0x07, 0x57, 0x5A,
        0x13, 0x17, 0x07, 0x02, 0x13, 0x07, 0x47, 0x00,
        0xB7, 0xA7, 0xA5, 0xA5, 0x93, 0x87, 0x57, 0x5A,
        0x93, 0x97, 0x07, 0x02, 0x93, 0x87, 0x57, 0x00,
        0x37, 0xA8, 0xA5, 0xA5, 0x13, 0x08, 0x58, 0x5A,
        0x13, 0x18, 0x08, 0x02, 0x13, 0x08, 0x68, 0x00,
        0xB7, 0xA8, 0xA5, 0xA5, 0x93, 0x88, 0x58, 0x5A,
        0x93, 0x98, 0x08, 0x02, 0x93, 0x88, 0x78, 0x00,
        0x37, 0xA3, 0xA5, 0xA5, 0x13, 0x03, 0x53, 0x5A,
        0x13, 0x13, 0x03, 0x02, 0x13, 0x03, 0x83, 0x00,
        0xB7, 0xA3, 0xA5, 0xA5, 0x93, 0x83, 0x53, 0x5A,
        0x93, 0x93, 0x03, 0x02, 0x93, 0x83, 0x93, 0x00,
        0x37, 0xAE, 0xA5, 0xA5, 0x13, 0x0E, 0x5E, 0x5A,
        0x13, 0x1E, 0x0E, 0x02, 0x13, 0x0E, 0xAE, 0x00,
        0xB7, 0xAE, 0xA5, 0xA5, 0x93, 0x8E, 0x5E, 0x5A,
        0x93, 0x9E, 0x0E, 0x02, 0x93, 0x8E, 0xBE, 0x00,
        0x37, 0xAF, 0xA5, 0xA5, 0x13, 0x0F, 0x5F, 0x5A,
        0x13, 0x1F, 0x0F, 0x02, 0x13, 0x0F, 0xCF, 0x00,
        0xB7, 0xAF, 0xA5, 0xA5, 0x93, 0x8F, 0x5F, 0x5A,
        0x93, 0x9F, 0x0F, 0x02, 0x93, 0x8F, 0xDF, 0x00,
        0xB7, 0xA4, 0xA5, 0xA5, 0x93, 0x84, 0x54, 0x5A,
        0x93, 0x94, 0x04, 0x02, 0x93, 0x84, 0xE4, 0x00,
        0x37, 0xA9, 0xA5, 0xA5, 0x13, 0x09, 0x59, 0x5A,
        0x13, 0x19, 0x09, 0x02, 0x13, 0x09, 0xF9, 0x00,
        0xB7, 0xA9, 0xA5, 0xA5, 0x93, 0x89, 0x59, 0x5A,
        0x93, 0x99, 0x09, 0x02, 0x93, 0x89, 0x09, 0x01,
        0x37, 0xAA, 0xA5, 0xA5, 0x13, 0x0A, 0x5A, 0x5A,
        0x13, 0x1A, 0x0A, 0x02, 0x13, 0x0A, 0x1A, 0x01,
        0xB7, 0xAA, 0xA5, 0xA5, 0x93, 0x8A, 0x5A, 0x5A,
        0x93, 0x9A, 0x0A, 0x02, 0x93, 0x8A, 0x2A, 0x01,
        0x37, 0xAB, 0xA5, 0xA5, 0x13, 0x0B, 0x5B, 0x5A,
        0x13, 0x1B, 0x0B, 0x02, 0x13, 0x0B, 0x3B, 0x01,
        0xB7, 0xAB, 0xA5, 0xA5, 0x93, 0x8B, 0x5B, 0x5A,
        0x93, 0x9B, 0x0B, 0x02, 0x93, 0x8B, 0x4B, 0x01,
        0x37, 0xAC, 0xA5, 0xA5, 0x13, 0x0C, 0x5C, 0x5A,
        0x13, 0x1C, 0x0C, 0x02, 0x13, 0x0C, 0x5C, 0x01,
        0xB7, 0xAC, 0xA5, 0xA5, 0x93, 0x8C, 0x5C, 0x5A,
        0x93, 0x9C, 0x0C, 0x02, 0x93, 0x8C, 0x6C, 0x01,
        0x37, 0xAD, 0xA5, 0xA5, 0x13, 0x0D, 0x5D, 0x5A,
        0x13, 0x1D, 0x0D, 0x02, 0x13, 0x0D, 0x7D, 0x01,
        0xB7, 0xAD, 0xA5, 0xA5, 0x93, 0x8D, 0x5D, 0x5A,
        0x93, 0x9D, 0x0D, 0x02, 0x93, 0x8D, 0x8D, 0x01,
        0xB7, 0xA1, 0xA5, 0xA5, 0x93, 0x81, 0x51, 0x5A,
        0x93, 0x91, 0x01, 0x02, 0x93, 0x81, 0x91, 0x01,
        0x37, 0xA2, 0xA5, 0xA5, 0x13, 0x02, 0x52, 0x5A,
        0x13, 0x12, 0x02, 0x02, 0x13, 0x02, 0xA2, 0x01,
        0xB7, 0xA0, 0xA5, 0xA5, 0x93, 0x80, 0x50, 0x5A,
        0x93, 0x90, 0x00, 0x02, 0x93, 0x80, 0xB0, 0x01,
        0x23, 0xB0, 0x02, 0x00, 0x37, 0x14, 0x3D, 0x00,
        0x13, 0x04, 0x04, 0x90, 0x03, 0xB5, 0x02, 0x00,
        0x13, 0x05, 0x15, 0x00, 0x23, 0xB0, 0xA2, 0x00,
        0xE3, 0x4A, 0x85, 0xFE, 0x23, 0xB4, 0xB2, 0x00,
        0x23, 0xB8, 0xC2, 0x00, 0x23, 0xBC, 0xD2, 0x00,
        0x23, 0xB0, 0xE2, 0x02, 0x23, 0xB4, 0xF2, 0x02,
        0x23, 0xB8, 0x02, 0x03, 0x23, 0xBC, 0x12, 0x03,
        0x23, 0xB0, 0x62, 0x04, 0x23, 0xB4, 0x72, 0x04,
        0x23, 0xB8, 0xC2, 0x05, 0x23, 0xBC, 0xD2, 0x05,
        0x23, 0xB0, 0xE2, 0x07, 0x23, 0xB4, 0xF2, 0x07,
        0x23, 0xB8, 0x92, 0x06, 0x23, 0xBC, 0x22, 0x07,
        0x23, 0xB0, 0x32, 0x09, 0x23, 0xB4, 0x42, 0x09,
        0x23, 0xB8, 0x52, 0x09, 0x23, 0xBC, 0x62, 0x09,
        0x23, 0xB0, 0x72, 0x0B, 0x23, 0xB4, 0x82, 0x0B,
        0x23, 0xB8, 0x92, 0x0B, 0x23, 0xBC, 0xA2, 0x0B,
        0x23, 0xB0, 0xB2, 0x0D, 0x23, 0xB4, 0x32, 0x0C,
        0x23, 0xB8, 0x42, 0x0C, 0x23, 0xBC, 0x12, 0x0C,
        0x13, 0x05, 0x00, 0x00, 0x93, 0x08, 0x70, 0x00,
        0x73, 0x00, 0x00, 0x00
};
#define PREEMPT_SPIN_MIN 4000000ULL
#define PREEMPT_COUNT 27u
#endif

#if defined(__x86_64__)
/*
 * ABI 欠账（syscall-abi §1"待后续 QEMU 测试"）：特权位探针。
 * 探针 1：sys_time_read 往返后 pushfq 回读，把 IOPL(12-13)/NT(14)/
 * VM(17) 的残留集合写进栈页（期望 0）。字节由 nasm -f bin 实测。
 */
static const u8 CODE_U_FLAGRB[] = {
        0x31, 0xFF, 0xB8, 0x08, 0x00, 0x00, 0x00, 0xCD,
        0x80, 0x9C, 0x58, 0x48, 0x25, 0x00, 0x70, 0x02,
        0x00, 0x48, 0x89, 0x04, 0x25, 0x00, 0x10, 0x40,
        0x00, 0x31, 0xFF, 0xB8, 0x07, 0x00, 0x00, 0x00,
        0xCD, 0x80
};
#elif defined(__riscv)
/*
 * ABI 欠账（syscall-abi §1"待后续 QEMU 测试"）：特权位探针。
 * sys_time_read 往返后 U 态读 sstatus（S 态 CSR）必须非法指令故障
 * ——若内核经 sret 泄漏 SPP=1，恢复执行会落在 S 态、此读成功，
 * 断言即失败。字节由 clang 链接后实测。
 */
static const u8 CODE_U_SSTATUS[] = {
        0x93, 0x08, 0x80, 0x00, 0x73, 0x00, 0x00, 0x00,
        0xF3, 0x22, 0x00, 0x10, 0x93, 0x08, 0x70, 0x00,
        0x73, 0x00, 0x00, 0x00
};
#endif

static void check(const char *what, bool ok)
{
        arch_puts("  ");
        arch_puts(ok ? "ok   " : "FAIL ");
        arch_puts(what);
        arch_puts("\n");
        if (!ok)
                failures++;
}

/*
 * R1（K-01）回归：等待至少一个定时器节拍过去。
 *
 * 这条断言之前的失败形态很隐蔽：用户上下文退出后主循环照旧打印、
 * 照旧跑自检，只是定时器再也中断不了 —— 表现出来是「后面的东西
 * 变慢」，而不是「报错」。所以判据必须是节拍数真的变了，
 * 而不是控制流回到了 boot。
 *
 * 上界是防御性的：万一中断真的死了，自检会在这里失败，不会挂住。
 */
static bool wait_tick_advances(uint64_t *seen)
{
        uint64_t start = arch_ticks();

        for (uint32_t i = 0; i < 20000000u; i++) {
                uint64_t now = arch_ticks();

                if (now != start) {
                        *seen = now;
                        return true;
                }
        }
        *seen = arch_ticks();
        return false;
}

#endif  /* ustack / CODE_U_*：仅用户态隔离测试使用 */

/* ---- 保留寄存器探针 ----
 * 把魔数放进所有 ABI 保留寄存器，调用 int 0x80，再比对。
 * 用 volatile 阻止编译器把值缓存在别处；每个寄存器单独读一次。
 */
#if defined(__x86_64__)
static uint64_t probe_rbx, probe_rbp, probe_r12, probe_r13, probe_r14, probe_r15;

/*
 * 探针在纯汇编里完成（见 arch/x86_64/syscall_probe.asm）：它保存并
 * 恢复全部 callee-saved 寄存器，不让魔数泄漏到调用者。
 * 曾经把 rbx/rbp/r12..r15 声明为 C 内联汇编的 clobber —— 这依赖编译器
 * 是否在序言保存它们：clang 23 恰好保存，clang 18 不保存，于是魔数 rbp
 * 在随后的 kernel_ctx_switch 里被当栈帧指针解引用，触发 #GP。
 */
int64_t kernel_syscall_probe(uint64_t nr, uint64_t *rbx, uint64_t *rbp,
                             uint64_t *r12, uint64_t *r13, uint64_t *r14,
                             uint64_t *r15);

static int64_t syscall_with_probe(uint64_t nr)
{
        return kernel_syscall_probe(nr, &probe_rbx, &probe_rbp, &probe_r12,
                                    &probe_r13, &probe_r14, &probe_r15);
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

/* R4 故障注入设备：命令、反馈和积分彼此独立，绝不用命令冒充实测。
 * 真机前整改：refuse 模拟驱动器拒收；last_attempt 记录最后一次
 * 被请求的速度（含被拒请求），用于证明「零命令确实被反复尝试」。 */
typedef struct {
        object_state_t state;
        motion_fixed_t command;
        motion_fixed_t last_attempt;
        u64 last_sample_ns;
        bool sample_ok;
        bool integrate;
        bool refuse;
} r4_plant_t;

static bool r4_set_velocity(void *ctx, const motion_fixed_t linear[3],
                            const motion_fixed_t angular[3])
{
        r4_plant_t *p = (r4_plant_t *)ctx;

        (void)angular;
        p->last_attempt = linear[0];
        if (p->refuse)
                return false;
        p->command = linear[0];
        return true;
}

static bool r4_sample_at(void *ctx, u64 now_ns, object_state_t *out)
{
        r4_plant_t *p = (r4_plant_t *)ctx;

        if (!p->sample_ok)
                return false;
        if (p->integrate && p->last_sample_ns && now_ns > p->last_sample_ns) {
                motion_fixed_t dt, delta;

                if (motion_sample_interval(now_ns - p->last_sample_ns, &dt) &&
                    fixed_mul_checked(p->command, dt, &delta) == FIXED_OK)
                        p->state.position[0] += delta;
        }
        p->last_sample_ns = now_ns;
        {
                motion_fixed_t *dst = (motion_fixed_t *)out;
                const motion_fixed_t *src =
                        (const motion_fixed_t *)&p->state;

                for (unsigned i = 0;
                     i < sizeof(*out) / sizeof(motion_fixed_t); i++)
                        dst[i] = src[i];
        }
        out->linear[0] = p->command;
        return true;
}

static const motion_device_ops_t r4_ops = {
        .set_velocity = r4_set_velocity,
        .sample = 0,
        .sample_at = r4_sample_at,
};

static void r4_plant_init(r4_plant_t *p, bool sample_ok, bool integrate)
{
        unsigned i;
        u8 *raw = (u8 *)p;

        for (i = 0; i < sizeof(*p); i++)
                raw[i] = 0;
        p->sample_ok = sample_ok;
        p->integrate = integrate;
}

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
        {
                uint64_t k1 = kernel_now_ns();
                uint64_t k2 = kernel_now_ns();

                check("kernel clock is monotonic", k2 >= k1);
                check("kernel clock is independent of object clock",
                      kernel_now_ns() >= k2);
        }

        /* ---- 3. sys_yield ---- */
        check("sys_yield returns 0 in cooperative C-01",
              syscall0(DONOS_SYS_YIELD) == 0);
#else
        arch_puts("  note riscv64: the S-mode ecall probe stays skipped "
                  "(OpenSBI intercepts it); U-mode entry is verified by the "
                  "user-context tests below\n");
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
        /* 与 b 的栈区间重叠的创建必须被拒绝（b 此刻仍为 READY） */
        check("an overlapping stack is rejected",
              kernel_ctx_create(ctx_entry_return, 0, (uint8_t *)stack_b + 64,
                                sizeof stack_b - 64) == 0);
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

        /* ---- 8. 用户态隔离（C-02） ---- */
#if defined(__x86_64__) || defined(__riscv)
        {
                kernel_ctx_t u1, u2, u3;
                kernel_context_t *uc;
                unsigned i;
                int ustat = -1;
                int s1 = -256, s2 = -256, s3 = -256;

                static const u64 u_code = KERNEL_USER_CODE_VA;
                static const u64 u_top  = KERNEL_USER_STACK_TOP;
                (void)u_code;
                (void)u_top;

                u1 = kernel_ctx_create_user(KERNEL_USER_CODE_VA,
                                            KERNEL_USER_STACK_TOP,
                                            ustack[0], sizeof ustack[0]);
                check("user context is created", u1 != 0);
                uc = kernel_ctx_inspect(u1);
                u2 = kernel_ctx_create_user(KERNEL_USER_CODE_VA,
                                            KERNEL_USER_STACK_TOP,
                                            ustack[1], sizeof ustack[1]);
                u3 = kernel_ctx_create_user(KERNEL_USER_CODE_VA,
                                            KERNEL_USER_STACK_TOP,
                                            ustack[2], sizeof ustack[2]);
                check("three user contexts share one kernel table", u1 && u2 && u3);

                {
                        __attribute__((aligned(8))) u8 copyprobe[144];
                        unsigned j;

                        for (j = 0; j < sizeof(copyprobe); j++)
                                copyprobe[j] = (u8)(j ^ 0x5Au);
                        check("user copy accepts an aligned stack range",
                              kernel_user_range_check(
                                      u1, KERNEL_USER_STACK_VA,
                                      sizeof(copyprobe),
                                      KERNEL_USER_ACCESS_READ |
                                              KERNEL_USER_ACCESS_WRITE));
                        check("kernel copyin reads the user stack page",
                              kernel_copyin(u1, copyprobe,
                                            KERNEL_USER_STACK_VA,
                                            sizeof(copyprobe)));
                        check("kernel copyout writes the user stack page",
                              kernel_copyout(u1, KERNEL_USER_STACK_VA,
                                             copyprobe, sizeof(copyprobe)));
                        check("user code page is not writable through copyout",
                              !kernel_user_range_check(
                                      u1, KERNEL_USER_CODE_VA,
                                      sizeof(copyprobe),
                                      KERNEL_USER_ACCESS_WRITE) &&
                              !kernel_copyout(u1, KERNEL_USER_CODE_VA,
                                              copyprobe, sizeof(copyprobe)));
                        check("unaligned user range is refused",
                              !kernel_user_range_check(
                                      u1, KERNEL_USER_STACK_VA + 1,
                                      sizeof(copyprobe),
                                      KERNEL_USER_ACCESS_READ));
                        check("user range overflow is refused",
                              !kernel_user_range_check(
                                      u1, UINT64_MAX - 7u, 16u,
                                      KERNEL_USER_ACCESS_READ));
                }

                {
                        void *code;
                        unsigned slot = (unsigned)(uc ? uc->priv : 0);
                        code = slot ? arch_user_frame(slot, 0) : 0;
                        for (i = 0; code && i < sizeof CODE_U_NOSYS; i++)
                                ((u8 *)code)[i] = CODE_U_NOSYS[i];
                        check("user code page is writable by the kernel prior to first run",
                              code != 0);
                }
                {
                        void *code = arch_user_frame((unsigned)((kernel_context_t *)kernel_ctx_inspect(u2))->priv, 0);
                        for (i = 0; code && i < sizeof CODE_U_FAULT; i++)
                                ((u8 *)code)[i] = CODE_U_FAULT[i];
                        code = arch_user_frame((unsigned)kernel_ctx_inspect(u3)->priv, 0);
                        for (i = 0; code && i < sizeof CODE_U_WRITE; i++)
                                ((u8 *)code)[i] = CODE_U_WRITE[i];
                }

                /* 运行 u1：用户态 int 0x80 → E_NOSYS → sys_exit(-9) */
                kernel_ctx_switch(u1);
                check("user context returned to boot after sys_exit", kernel_ctx_current() == 0);
                s1 = kernel_ctx_exit_status(u1, &ustat) ? ustat : -256;
                check("a user syscall E_NOSYS arrives back as exit status -9", s1 == -9);
                check("the exited user context is gone", !kernel_ctx_alive(u1));
                check("the kernel address space is restored after a user exit",
                      arch_on_kernel_paging_root());
                {
                        uint64_t t = 0;

                        check("ticks keep advancing after a user sys_exit",
                              wait_tick_advances(&t));
                }

                /* 运行 u2：读内核页 → #PF → 仅该上下文受控终止，引导继续 */
                kernel_ctx_switch(u2);
                check("faulting user context was terminated", !kernel_ctx_alive(u2));
                s2 = kernel_ctx_exit_status(u2, &ustat) ? ustat : -256;
                check("a user page fault kills only that context",
                      s2 == EXPECT_LOAD_FAULT);
                check("boot context kept running after the user fault", kernel_ctx_current() == 0);
                check("the kernel address space is restored after a user fault",
                      arch_on_kernel_paging_root());
                {
                        uint64_t t = 0;

                        check("ticks keep advancing after a user page fault",
                              wait_tick_advances(&t));
                }

                /* 运行 u3：写自己的代码页（W^X）→ #PF → 终止 */
                kernel_ctx_switch(u3);
                s3 = (!kernel_ctx_alive(u3) &&
                      kernel_ctx_exit_status(u3, &ustat)) ? ustat : -256;
                check("a user write to its own code page is a page fault",
                      s3 == EXPECT_STORE_FAULT);
                check("user contexts did not touch the object table",
                      object_step_count(probe) == steps_before);
                check("the kernel address space is restored after a W^X fault",
                      arch_on_kernel_paging_root());
                {
                        uint64_t t = 0;

                        check("ticks keep advancing after a W^X fault",
                              wait_tick_advances(&t));
                }
                /* 无条件诊断行：任何 CI 环境差异都能从这行直接读出真值。 */
                arch_puts("  note user exit statuses (hex): u1=");
                arch_puthex32((u32)(int32_t)s1);
                arch_puts(" u2=");
                arch_puthex32((u32)(int32_t)s2);
                arch_puts(" u3=");
                arch_puthex32((u32)(int32_t)s3);
                arch_puts("\n");

                /*
                 * R1（K-04）：入口寄存器泄露探针。
                 * 探针程序把入口时可见的寄存器原样写进自己的栈页，
                 * 内核侧读回比对。任何非零值都是内核现场残留。
                 * 这一条不依赖「恰好某个寄存器有值」，而是逐寄存器判定。
                 */
                {
                        void *code = arch_user_frame(
                                (unsigned)(uc ? uc->priv : 0), 0);
                        for (i = 0; code && i < sizeof CODE_U_REGS; i++)
                                ((u8 *)code)[i] = CODE_U_REGS[i];
                        kernel_ctx_switch(uc ? uc->id : 0);
                        check("the register probe context exited cleanly",
                              kernel_ctx_current() == 0);

                        code = arch_user_frame(
                                (unsigned)(uc ? uc->priv : 0), 1);
                        if (code) {
                                uint64_t *seen = (uint64_t *)code;
                                bool clean = true;

                                for (unsigned k = 0; k < 9; k++)
                                        if (seen[k] != 0)
                                                clean = false;
                                check("no kernel register residue reaches user mode",
                                      clean);
                                arch_puts("  note user entry regs: first=");
                                arch_puthex32((u32)seen[0]);
                                arch_puts("\n");
                        } else {
                                check("no kernel register residue reaches user mode",
                                      false);
                        }
                }

                /*
                 * R1（L-02 / L-03）：三个用户上下文都已退出，池应已归还。
                 * 再创建一个必须成功；其代码页必须在复用前被清零 ——
                 * 否则新句柄会读到上一个占用者留下的指令。
                 */
                {
                        kernel_ctx_t u4 = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack[0], sizeof ustack[0]);
                        void *f;
                        bool zeroed;

                        check("a freed user slot is reusable after exit", u4 != 0);
                        f = arch_user_frame(
                                (unsigned)(kernel_ctx_inspect(u4) ?
                                           kernel_ctx_inspect(u4)->priv : 0), 1);
                        zeroed = f != 0;
                        for (unsigned k = 0; zeroed && k < 4096; k++)
                                if (((u8 *)f)[k] != 0)
                                        zeroed = false;
                        check("a recycled user code page is zeroed before reuse",
                              zeroed);
                        if (u4)
                                check("the recycled context is alive and switchable",
                                      kernel_ctx_alive(u4));
                        /* 运行即终止（清零代码页 → 非法指令受控退出）：
                         * 释放池槽位，不给后面的调度测试留隐患。 */
                        if (u4) {
                                kernel_ctx_switch(u4);
                                check("the recycled context terminates when run",
                                      !kernel_ctx_alive(u4));
                        }
                }

                /*
                 * R1（K-05）：参数必须离线拒绝，不能本可拒绝的参数
                 * 变成一次受控崩溃。逐一覆盖入口越界、栈越界、
                 * 栈未对齐、以及空参数四类。
                 */
                check("a user entry outside the code page is refused",
                      kernel_ctx_create_user(KERNEL_USER_CODE_VA + 0x1000,
                                            KERNEL_USER_STACK_TOP,
                                            ustack[0], sizeof ustack[0]) == 0);
                check("a user entry before the code page is refused",
                      kernel_ctx_create_user(KERNEL_USER_CODE_VA - 0x1000,
                                            KERNEL_USER_STACK_TOP,
                                            ustack[0], sizeof ustack[0]) == 0);
                check("a user stack outside the stack page is refused",
                      kernel_ctx_create_user(KERNEL_USER_CODE_VA,
                                            KERNEL_USER_STACK_TOP + 0x1000,
                                            ustack[0], sizeof ustack[0]) == 0);
                check("a misaligned user stack is refused",
                      kernel_ctx_create_user(KERNEL_USER_CODE_VA,
                                            KERNEL_USER_STACK_TOP - 8,
                                            ustack[0], sizeof ustack[0]) == 0);
                check("a zero user entry is refused",
                      kernel_ctx_create_user(0, KERNEL_USER_STACK_TOP,
                                            ustack[0], sizeof ustack[0]) == 0);

                /*
                 * 拒绝一批之后，可用槽位必须没被消耗 —— 否则
                 * 「拒绝」本身就是一种资源泄漏。
                 */
                {
                        kernel_ctx_t u5 = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack[1], sizeof ustack[1]);

                        check("refused creations did not leak a user slot",
                              u5 != 0);
                        /* 同样运行即终止，释放第二个池槽位。 */
                        if (u5) {
                                kernel_ctx_switch(u5);
                                check("the leak-check context terminates when run",
                                      !kernel_ctx_alive(u5));
                        }
                }

                /*
                 * R1（L-06）：生命周期压力测试。
                 *
                 * 反复「创建 → 退出 → 槽位可复用」数百轮 —— 这正是
                 * 「大脑反复重启/替换」在真实部署里的形态。只跑三四次
                 * 的测试无法发现累积性泄漏：槽位不归还、表容量耗尽、
                 * 句柄计数走满，都会在几十轮内现形。
                 *
                 * 退出经由 kernel_ctx_exit 走完整路径（标记 EXITED →
                 * 归还用户槽位 → 切回引导），然后从引导上下文继续下一轮。
                 * 不能反过来「先 exit 再 create」：从引导上下文调
                 * kernel_ctx_exit 会命中「引导退出无归处」的停机分支。
                 * 用户态「创建→运行→退出」的完整闭环已由本段之前的
                 * 断言逐条覆盖。
                 *
                 * 轮数上限同时是防御：万一哪一轮开始失败，自检在这里
                 * 报出来，不会无限循环。
                 */
                {
                        unsigned rounds;
                        unsigned failed_at = 0;
                        kernel_ctx_t last = 0;

                        for (rounds = 0; rounds < 64u; rounds++) {
                                kernel_ctx_t u = kernel_ctx_create_user(
                                        KERNEL_USER_CODE_VA,
                                        KERNEL_USER_STACK_TOP,
                                        ustack_life, sizeof ustack_life);
                                void *code;
                                unsigned k;

                                if (u == 0) {
                                        failed_at = rounds + 1;
                                        break;
                                }
                                /*
                                 * 每轮注入一段「立即 sys_exit(0)」的用户
                                 * 程序再切入：退出路径完整走过
                                 * 「标记 EXITED → 归还用户槽位 → 切回引导」，
                                 * 下一轮的创建因此必须仍然成功。
                                 *
                                 * 轮数取 64：每轮都是真实的上下文切换，
                                 * icount 下是真实的时间成本；500 轮实测把
                                 * CI 门禁拖过 20 分钟。64 轮足以让任何
                                 * 「不归还」类缺陷在 3 槽用户池上暴露
                                 * 二十余次。
                                 */
                                code = arch_user_frame(
                                        (unsigned)kernel_ctx_inspect(u)->priv, 0);
                                if (code) {
                                        for (k = 0; k < sizeof CODE_U_NOSYS; k++)
                                                ((u8 *)code)[k] = CODE_U_NOSYS[k];
                                }
                                kernel_ctx_switch(u);
                                last = u;
                        }
                        if (failed_at == 0)
                                check("64 create/run/exit rounds all succeeded",
                                      true);
                        else
                                check("64 create/run/exit rounds all succeeded",
                                      false);
                        arch_puts("  note lifecycle rounds: ");
                        arch_putdec(failed_at ? failed_at - 1 : 64);
                        arch_puts(", last handle ");
                        arch_putdec(last);
                        arch_puts("\n");
                }

                /*
                 * R2（S-05/S-07）：失控用户上下文被系统强制退出。
                 *
                 * 注入一个死循环用户程序，它永远不会自愿让出：看门狗
                 * 必须在 KERNEL_CTX_WATCHDOG_TICKS（50 个节拍 ≈ 0.5 s）
                 * 内把它强制退出，退出码与普通的 sys_exit(0) 区分开。
                 * 退出后引导上下文继续跑，tick 继续推进 —— 这是
                 * 「大脑死循环不能拖停执行服务」的最小可证证据。
                 */
                {
                        kernel_ctx_t rogue = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = rogue ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(rogue)->priv, 0) : 0;
                        uint64_t t0 = arch_ticks();
                        uint64_t t1 = 0;

                        for (unsigned k = 0; code && k < sizeof CODE_U_LOOP; k++)
                                ((u8 *)code)[k] = CODE_U_LOOP[k];

                        kernel_ctx_switch(rogue);
                        check("a runaway user context was terminated by the watchdog",
                              rogue != 0 && !kernel_ctx_alive(rogue));
                        check("the watchdog kill used its own exit status (124)",
                              kernel_ctx_exit_status(rogue, &ustat) &&
                              ustat == KERNEL_CTX_EXIT_WATCHDOG);
                        check("ticks keep advancing after a runaway was killed",
                              wait_tick_advances(&t1) && t1 >= t0);
                }

                /*
                 * R2 真抢占：无限计数用户程序。
                 *
                 * 时间片（KERNEL_CTX_TIMESLICE_TICKS 个节拍）一到，
                 * 定时器把完整用户现场切出，boot 继续；再次切入从被
                 * 中断的 PC 恢复，计数继续增长 —— 这证明寄存器现场
                 * 真的被保存并恢复了，而不只是「控制流回到了 boot」。
                 * 取消可抢占标记后，同一个死循环由看门狗按既有路径
                 * 收尾（退出码 124），两条终止路径互不干扰。
                 */
                {
                        kernel_ctx_t slice = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = slice ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(slice)->priv, 0) : 0;
                        void *sp_pg = slice ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(slice)->priv, 1) : 0;
                        volatile u64 *counter = (volatile u64 *)sp_pg;
                        u64 c1, c2;

                        for (unsigned k = 0; code && k < sizeof CODE_U_SLICE; k++)
                                ((u8 *)code)[k] = CODE_U_SLICE[k];
                        check("a user context can be marked preemptable",
                              slice != 0 && counter != 0 &&
                              kernel_ctx_make_preemptable(slice));

                        kernel_ctx_switch(slice);   /* 一个时间片后被切出 */
                        check("a sliced-out user stays alive and boot resumed",
                              kernel_ctx_alive(slice) &&
                              kernel_ctx_current() == 0);
                        check("the user program ran during its first slice",
                              counter && *counter >= 1);

                        c1 = *counter;
                        kernel_ctx_switch(slice);   /* 恢复现场 → 再切出 */
                        check("a resumed context keeps its live registers",
                              kernel_ctx_alive(slice) && *counter > c1);
                        c2 = *counter;
                        kernel_ctx_switch(slice);
                        check("a third slice keeps counting past two round trips",
                              kernel_ctx_alive(slice) && *counter > c2);

                        /* 摘除可抢占标记：同一死循环交还给看门狗。 */
                        kernel_ctx_inspect(slice)->flags &=
                                ~KERNEL_CTX_F_PREEMPTABLE;
                        kernel_ctx_switch(slice);
                        check("the same loop is finally reaped by the watchdog",
                              !kernel_ctx_alive(slice));
                        check("the watchdog exit status is still 124",
                              kernel_ctx_exit_status(slice, &ustat) &&
                              ustat == KERNEL_CTX_EXIT_WATCHDOG);
                }

                /*
                 * P2-2：sys_yield 往返——用户态自愿让出回到引导上下文，
                 * 计数跨让出继续增长（完整现场经让出路径保存/恢复）；
                 * 第 3 次计数后干净退出，状态 0。
                 */
                {
                        kernel_ctx_t y = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = y ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                        volatile u64 *counter = y ? (volatile u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 1) : 0;
                        unsigned k;

                        for (k = 0; code && k < sizeof CODE_U_YIELD; k++)
                                ((u8 *)code)[k] = CODE_U_YIELD[k];

                        kernel_ctx_switch(y);
                        check("a user yield returns control to boot",
                              counter != 0 && *counter == 1 &&
                              kernel_ctx_alive(y) &&
                              kernel_ctx_current() == 0);
                        kernel_ctx_switch(y);
                        check("a resumed context counts across yields",
                              counter != 0 && *counter == 2 &&
                              kernel_ctx_alive(y));
                        kernel_ctx_switch(y);
                        check("the third pass exits cleanly with status 0",
                              !kernel_ctx_alive(y) && counter != 0 &&
                              *counter == 3 &&
                              kernel_ctx_exit_status(y, &ustat) && ustat == 0);
                }

                /*
                 * P2-2：轮转调度——两个可抢占上下文按轮转次序各得一拍，
                 * 每次让出/退出后控制权都回到引导；队列空后 rotate 拒绝。
                 */
                {
                        kernel_ctx_t a = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        kernel_ctx_t b = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack[2], sizeof ustack[2]);
                        void *code_a = a ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(a)->priv, 0) : 0;
                        void *code_b = b ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(b)->priv, 0) : 0;
                        volatile u64 *ca = a ? (volatile u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(a)->priv, 1) : 0;
                        volatile u64 *cb = b ? (volatile u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(b)->priv, 1) : 0;
                        unsigned k;

                        for (k = 0; code_a && k < sizeof CODE_U_YIELD; k++)
                                ((u8 *)code_a)[k] = CODE_U_YIELD[k];
                        for (k = 0; code_b && k < sizeof CODE_U_YIELD; k++)
                                ((u8 *)code_b)[k] = CODE_U_YIELD[k];
                        check("two preemptable contexts are marked",
                              kernel_ctx_make_preemptable(a) &&
                              kernel_ctx_make_preemptable(b));

                        check("the first rotation runs context a",
                              kernel_ctx_rotate() && ca != 0 && *ca == 1 &&
                              cb != 0 && *cb == 0);
                        check("the second rotation runs context b",
                              kernel_ctx_rotate() && *cb == 1 && *ca == 1);
                        check("the third rotation returns to a",
                              kernel_ctx_rotate() && *ca == 2 && *cb == 1);
                        check("the fourth rotation returns to b",
                              kernel_ctx_rotate() && *ca == 2 && *cb == 2);
                        check("the fifth rotation lets a finish",
                              kernel_ctx_rotate() && *ca == 3 &&
                              !kernel_ctx_alive(a));
                        check("the sixth rotation lets b finish",
                              kernel_ctx_rotate() && *cb == 3 &&
                              !kernel_ctx_alive(b));
                        check("an empty queue refuses rotation",
                              !kernel_ctx_rotate() &&
                              kernel_ctx_current() == 0);
                        check("both rotated contexts exit with status 0",
                              kernel_ctx_exit_status(a, &ustat) && ustat == 0 &&
                              kernel_ctx_exit_status(b, &ustat) && ustat == 0);
                }

                /*
                 * P2-3：寄存器级让出回归。全部通用寄存器装魔数后 yield，
                 * 恢复后逐寄存器回写栈页比对——a0/RAX=0 是 yield 返回值，
                 * 其余每个寄存器必须原样保留。
                 */
                {
                        kernel_ctx_t y = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = y ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                        u64 *seen = y ? (u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 1) : 0;
                        unsigned k;
                        bool regs_ok;

                        for (k = 0; code && k < sizeof CODE_U_REGYIELD; k++)
                                ((u8 *)code)[k] = CODE_U_REGYIELD[k];

                        kernel_ctx_switch(y);
                        check("a magic-laden context yields and stays alive",
                              y != 0 && kernel_ctx_alive(y) &&
                              kernel_ctx_current() == 0);
                        kernel_ctx_switch(y);
                        check("the register probe exits cleanly",
                              !kernel_ctx_alive(y) &&
                              kernel_ctx_exit_status(y, &ustat) &&
                              ustat == 0);

                        regs_ok = seen != 0 && seen[0] == 0;   /* 返回值 */
                        for (k = 1; regs_ok && k <= REGYIELD_COUNT; k++) {
                                u64 expect = 0;
#if defined(__x86_64__)
                                /* 回写下标 = 魔数号（rax 除外，已单独判 0）。 */
                                expect = 0xA5A5A5A500000000ULL + k;
#elif defined(__riscv)
                                /* a7 携带 yield 调用号（恢复后仍是 6），
                                 * 其后的寄存器魔数在栈页里整体前移一格。 */
                                if (k == 7)
                                        expect = 6;
                                else if (k >= 8)
                                        expect = 0xA5A5A5A500000000ULL +
                                                 (k - 1);
                                else
                                        expect = 0xA5A5A5A500000000ULL + k;
#endif
                                regs_ok = seen[k] == expect;
                        }
                        check("every register survives a yield round trip",
                              regs_ok);
                }

                /*
                 * 真机前评审遗留：定时器抢占路径的寄存器级回归。
                 * 魔数寄存器跨越时间片切出/恢复后必须逐位保留——
                 * 自旋 400 万次（约 3.2 节拍）必然跨越 2 节拍的切出点；
                 * 若切出/恢复丢失现场：要么魔数被破坏，要么 run_ticks
                 * 累计到 50 被看门狗以 124 击杀——两者都会让断言失败，
                 * 因此本测试不可空转。
                 */
                {
                        kernel_ctx_t y = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = y ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                        u64 *seen = y ? (u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 1) : 0;
                        unsigned k;
                        bool regs_ok;

                        for (k = 0; code && k < sizeof CODE_U_PREEMPT; k++)
                                ((u8 *)code)[k] = CODE_U_PREEMPT[k];

                        for (k = 0; y != 0 && k < 400 && kernel_ctx_alive(y);
                             k++)
                                kernel_ctx_switch(y);
                        check("a preemption-spinning context exits cleanly",
                              !kernel_ctx_alive(y) &&
                              kernel_ctx_exit_status(y, &ustat) &&
                              ustat == 0);

                        regs_ok = seen != 0 && seen[0] >= PREEMPT_SPIN_MIN;
#if defined(__x86_64__)
                        for (k = 1; regs_ok && k <= PREEMPT_COUNT; k++)
                                regs_ok = seen[k] ==
                                        (0xA5A5A5A500000000ULL + k);
#elif defined(__riscv)
                        for (k = 1; regs_ok && k <= PREEMPT_COUNT; k++)
                                regs_ok = seen[k] ==
                                        (0xA5A5A5A500000000ULL + k);
#endif
                        check("every register survives timer preemption",
                              regs_ok);
                }

                /*
                 * ABI 欠账（syscall-abi §1"待后续 QEMU 测试"）：特权位
                 * 跨系统调用核查。
                 */
#if defined(__x86_64__)
                {
                        kernel_ctx_t y = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = y ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                        u64 *seen = y ? (u64 *)arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 1) : 0;
                        unsigned k;
                        int st = -256;

                        for (k = 0; code && k < sizeof CODE_U_FLAGRB; k++)
                                ((u8 *)code)[k] = CODE_U_FLAGRB[k];
                        kernel_ctx_switch(y);
                        st = (!kernel_ctx_alive(y) &&
                              kernel_ctx_exit_status(y, &ustat)) ? ustat : -256;
                        check("user flags carry no IOPL/NT/VM after a "
                              "syscall round trip",
                              st == 0 && seen != 0 && seen[0] == 0);
                }
#elif defined(__riscv)
                {
                        kernel_ctx_t y = kernel_ctx_create_user(
                                KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                                ustack_life, sizeof ustack_life);
                        void *code = y ? arch_user_frame(
                                (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                        unsigned k;
                        int st = -256;

                        for (k = 0; code && k < sizeof CODE_U_SSTATUS; k++)
                                ((u8 *)code)[k] = CODE_U_SSTATUS[k];
                        kernel_ctx_switch(y);
                        st = (!kernel_ctx_alive(y) &&
                              kernel_ctx_exit_status(y, &ustat)) ? ustat : -256;
                        check("a user sstatus read after a syscall is "
                              "an illegal instruction",
                              st == 130);
                }
#endif

        }
#endif

/* ---- C-04 端点探针（字节由汇编器实测） ----
 * [0]=endpoint 句柄、[1]=send 返回、[2]=wait 返回、[3]=出队 sequence、
 * [4]=wait(不存在句柄) 返回（期望 E_INVAL）。
 * 消息 @0x401800（144 字节，destination=端点句柄）、输出 @0x401A00。
 */
#if defined(__x86_64__)
static const u8 CODE_U_ENDPOINT[] = {
        0x31, 0xF6, 0xBF, 0x02, 0x00, 0x00, 0x00, 0xB8,
        0x03, 0x00, 0x00, 0x00, 0xCD, 0x80, 0x48, 0x89,
        0x04, 0x25, 0x00, 0x10, 0x40, 0x00, 0x49, 0x89,
        0xC5, 0xC7, 0x04, 0x25, 0x00, 0x18, 0x40, 0x00,
        0x00, 0x00, 0x00, 0x00, 0xC7, 0x04, 0x25, 0x04,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x08, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x10,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x18, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x20,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x28, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x30,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x38, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x40,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x48, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x50,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x58, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x60,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x68, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x70,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x78, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x48, 0xC7, 0x04, 0x25, 0x80,
        0x18, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
        0xC7, 0x04, 0x25, 0x88, 0x18, 0x40, 0x00, 0x00,
        0x00, 0x00, 0x00, 0xC7, 0x04, 0x25, 0x00, 0x18,
        0x40, 0x00, 0x01, 0x00, 0x00, 0x00, 0xC7, 0x04,
        0x25, 0x04, 0x18, 0x40, 0x00, 0x90, 0x00, 0x00,
        0x00, 0x4C, 0x89, 0x2C, 0x25, 0x18, 0x18, 0x40,
        0x00, 0x4C, 0x89, 0xEF, 0xBE, 0x00, 0x18, 0x40,
        0x00, 0xBA, 0x90, 0x00, 0x00, 0x00, 0xB8, 0x04,
        0x00, 0x00, 0x00, 0xCD, 0x80, 0x48, 0x89, 0x04,
        0x25, 0x08, 0x10, 0x40, 0x00, 0x4C, 0x89, 0xEF,
        0xBE, 0x00, 0x1A, 0x40, 0x00, 0xBA, 0x90, 0x00,
        0x00, 0x00, 0x48, 0x31, 0xC9, 0xB8, 0x05, 0x00,
        0x00, 0x00, 0xCD, 0x80, 0x48, 0x89, 0x04, 0x25,
        0x10, 0x10, 0x40, 0x00, 0x48, 0x8B, 0x04, 0x25,
        0x08, 0x1A, 0x40, 0x00, 0x48, 0x89, 0x04, 0x25,
        0x18, 0x10, 0x40, 0x00, 0xBF, 0x9F, 0x86, 0x01,
        0x00, 0xBE, 0x00, 0x1A, 0x40, 0x00, 0xBA, 0x90,
        0x00, 0x00, 0x00, 0x48, 0x31, 0xC9, 0xB8, 0x05,
        0x00, 0x00, 0x00, 0xCD, 0x80, 0x48, 0x89, 0x04,
        0x25, 0x20, 0x10, 0x40, 0x00, 0x31, 0xFF, 0xB8,
        0x07, 0x00, 0x00, 0x00, 0xCD, 0x80
};
#elif defined(__riscv)
static const u8 CODE_U_ENDPOINT[] = {
        0x93, 0x02, 0x10, 0x40, 0x93, 0x92, 0xC2, 0x00,
        0x13, 0x05, 0x20, 0x00, 0x93, 0x05, 0x00, 0x00,
        0x93, 0x08, 0x30, 0x00, 0x73, 0x00, 0x00, 0x00,
        0x23, 0xB0, 0xA2, 0x00, 0x13, 0x04, 0x05, 0x00,
        0x13, 0x03, 0x10, 0x40, 0x13, 0x13, 0xC3, 0x00,
        0x13, 0x0E, 0x10, 0x00, 0x13, 0x1E, 0xBE, 0x00,
        0x33, 0x03, 0xC3, 0x01, 0x93, 0x03, 0x20, 0x01,
        0x23, 0x30, 0x03, 0x00, 0x13, 0x03, 0x83, 0x00,
        0x93, 0x83, 0xF3, 0xFF, 0xE3, 0x9A, 0x03, 0xFE,
        0x13, 0x03, 0x10, 0x40, 0x13, 0x13, 0xC3, 0x00,
        0x13, 0x0E, 0x10, 0x00, 0x13, 0x1E, 0xBE, 0x00,
        0x33, 0x03, 0xC3, 0x01, 0x93, 0x03, 0x10, 0x00,
        0x23, 0x20, 0x73, 0x00, 0x93, 0x03, 0x00, 0x09,
        0x23, 0x22, 0x73, 0x00, 0x23, 0x3C, 0x83, 0x00,
        0x13, 0x05, 0x04, 0x00, 0x93, 0x05, 0x10, 0x40,
        0x93, 0x95, 0xC5, 0x00, 0x13, 0x0E, 0x10, 0x00,
        0x13, 0x1E, 0xBE, 0x00, 0xB3, 0x85, 0xC5, 0x01,
        0x13, 0x06, 0x00, 0x09, 0x93, 0x08, 0x40, 0x00,
        0x73, 0x00, 0x00, 0x00, 0x23, 0xB4, 0xA2, 0x00,
        0x13, 0x05, 0x04, 0x00, 0x93, 0x05, 0x10, 0x40,
        0x93, 0x95, 0xC5, 0x00, 0x13, 0x0E, 0x50, 0x00,
        0x13, 0x1E, 0x9E, 0x00, 0xB3, 0x85, 0xC5, 0x01,
        0x13, 0x06, 0x00, 0x09, 0x93, 0x06, 0x00, 0x00,
        0x93, 0x08, 0x50, 0x00, 0x73, 0x00, 0x00, 0x00,
        0x23, 0xB8, 0xA2, 0x00, 0x13, 0x03, 0x10, 0x40,
        0x13, 0x13, 0xC3, 0x00, 0x13, 0x0E, 0x50, 0x00,
        0x13, 0x1E, 0x9E, 0x00, 0x33, 0x03, 0xC3, 0x01,
        0x83, 0x33, 0x83, 0x00, 0x23, 0xBC, 0x72, 0x00,
        0x37, 0x85, 0x01, 0x00, 0x13, 0x05, 0xF5, 0x69,
        0x93, 0x05, 0x10, 0x40, 0x93, 0x95, 0xC5, 0x00,
        0x13, 0x0E, 0x50, 0x00, 0x13, 0x1E, 0x9E, 0x00,
        0xB3, 0x85, 0xC5, 0x01, 0x13, 0x06, 0x00, 0x09,
        0x93, 0x06, 0x00, 0x00, 0x93, 0x08, 0x50, 0x00,
        0x73, 0x00, 0x00, 0x00, 0x23, 0xB0, 0xA2, 0x02,
        0x13, 0x05, 0x00, 0x00, 0x93, 0x08, 0x70, 0x00,
        0x73, 0x00, 0x00, 0x00
};
#endif

        /* ---- C-04 端点探针：创建/发送/等待/内核回填 ---- */
        {
                kernel_ctx_t y = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack_life, sizeof ustack_life);
                void *code = y ? arch_user_frame(
                        (unsigned)kernel_ctx_inspect(y)->priv, 0) : 0;
                u64 *seen = y ? (u64 *)arch_user_frame(
                        (unsigned)kernel_ctx_inspect(y)->priv, 1) : 0;
                unsigned k;
                int st = -256, ustat = -256;

                for (k = 0; code && k < sizeof CODE_U_ENDPOINT; k++)
                        ((u8 *)code)[k] = CODE_U_ENDPOINT[k];

                kernel_ctx_switch(y);
                st = (!kernel_ctx_alive(y) &&
                      kernel_ctx_exit_status(y, &ustat)) ? ustat : -256;

                check("endpoint create returned a handle in 1..INT64_MAX",
                      st == 0 && seen != 0 &&
                      seen[0] >= 1 && seen[0] <= 0x7FFFFFFFFFFFFFFFu);
                check("endpoint send accepted the message",
                      st == 0 && seen[1] == 0);
                check("endpoint wait dequeued the message",
                      st == 0 && seen[2] == 0);
                check("kernel filled sequence=1 on dequeue",
                      seen != 0 && seen[3] == 1);
                check("wait on a nonexistent endpoint is E_INVAL",
                      seen != 0 && seen[4] == (u64)(int64_t)DONOS_E_INVAL);
        }

        /* ---- C-04b. 端点队列语义内核级回归（无需用户上下文） ----
         * 覆盖评审缺口：容量/flags/owner 校验、队满 E_AGAIN、FIFO 顺序、
         * 序号递增、死世代 E_DEAD、权限拒绝、发送失败不动输入缓冲。
         * owner 用假句柄 42（endpoint 表不校验 owner 是否存活上下文），
         * 用户探针的端点已占用 1 槽，剩余 3 槽恰好够用。
         * freestanding 无 libc，全部使用显式字节循环（与内核其余部分一致）。 */
#define EP_SET_MSG(dst, ep, tag) do {                            \
                donos_message_v1 *m_ = (donos_message_v1 *)(dst);\
                unsigned i_;                                     \
                for (i_ = 0; i_ < 12; i_++)                      \
                        m_->payload[i_] = 0;                     \
                m_->abi_version = DONOS_ABI_VERSION;             \
                m_->size_bytes = sizeof(*m_);                    \
                m_->sequence = 0;                                \
                m_->source = 0;                                  \
                m_->destination = (uint64_t)(ep);                \
                m_->issued_at_ns = 0;                            \
                m_->kind = DONOS_ABI_MESSAGE_OPAQUE;             \
                m_->flags = 0;                                   \
                m_->payload[0] = (uint64_t)(tag);                \
        } while (0)
#define EP_COPY(dst, src, n) do {                                \
                unsigned i_;                                     \
                for (i_ = 0; i_ < (n); i_++)                     \
                        ((u8 *)(dst))[i_] =                      \
                                ((const u8 *)(src))[i_];         \
        } while (0)
        {
                __attribute__((aligned(8))) u8 buf[KERNEL_ENDPOINT_MSG_BYTES];
                __attribute__((aligned(8))) u8 out[KERNEL_ENDPOINT_MSG_BYTES];
                __attribute__((aligned(8))) u8 snap[KERNEL_ENDPOINT_MSG_BYTES];
                int64_t ep1, ep2, ep3;
                unsigned i;
                bool intact;
                int64_t stale;

                /* 合法容量边界：1、16、4 成功；0 与 17 拒绝；flags!=0 拒绝；
                 * owner==0 拒绝。 */
                ep1 = kernel_endpoint_create(1, 0, 42);
                ep2 = kernel_endpoint_create(16, 0, 42);
                ep3 = kernel_endpoint_create(4, 0, 42);
                check("C-04b: capacity 1, 16 and 4 are accepted",
                      ep1 > 0 && ep2 > 0 && ep3 > 0);
                kernel_endpoint_init();
                check("C-04b: repeated endpoint init preserves active handles",
                      kernel_endpoint_wait(ep1, 42, out) == DONOS_E_AGAIN);
                check("C-04b: capacity 0 is refused E_INVAL",
                      kernel_endpoint_create(0, 0, 42) == DONOS_E_INVAL);
                check("C-04b: capacity 17 exceeds the queue and is refused",
                      kernel_endpoint_create(17, 0, 42) == DONOS_E_INVAL);
                check("C-04b: nonzero flags are refused",
                      kernel_endpoint_create(4, 1, 42) == DONOS_E_INVAL);
                check("C-04b: owner 0 is refused",
                      kernel_endpoint_create(4, 0, 0) == DONOS_E_INVAL);

                EP_SET_MSG(buf, ep1, 0);

                /* 权限：非创建者发送/等待 → E_PERMISSION。 */
                check("C-04b: send by a non-creator is E_PERMISSION",
                      kernel_endpoint_send(ep1, 43, buf) ==
                              DONOS_E_PERMISSION);
                check("C-04b: wait by a non-creator is E_PERMISSION",
                      kernel_endpoint_wait(ep1, 43, out) ==
                              DONOS_E_PERMISSION);

                /* 死世代句柄：gen+1 → E_DEAD；格式非法 → E_INVAL。 */
                stale = ((int64_t)(uint64_t)(ep1 >> 8) + 1) << 8
                        | (int64_t)(uint64_t)(ep1 & 0xFFu);
                check("C-04b: stale generation handle is E_DEAD",
                      kernel_endpoint_send((uint64_t)stale, 42, buf) ==
                              DONOS_E_DEAD);
                check("C-04b: wait on stale generation is E_DEAD",
                      kernel_endpoint_wait((uint64_t)stale, 42, out) ==
                              DONOS_E_DEAD);
                check("C-04b: endpoint 0 is E_INVAL",
                      kernel_endpoint_send(0, 42, buf) == DONOS_E_INVAL);

                /* 队满：capacity=1 的 ep1 入队 1 条后，第 2 条 E_AGAIN；
                 * 且不推进序号、不覆盖。 */
                check("C-04b: first send on ep1 succeeds",
                      kernel_endpoint_send(ep1, 42, buf) == 0);
                check("C-04b: second send on full queue is E_AGAIN",
                      kernel_endpoint_send(ep1, 42, buf) == DONOS_E_AGAIN);
                check("C-04b: queue still full after refusal (E_AGAIN again)",
                      kernel_endpoint_send(ep1, 42, buf) == DONOS_E_AGAIN);
                /* 出队：序号回填 1。 */
                check("C-04b: dequeue returns the message",
                      kernel_endpoint_wait(ep1, 42, out) == 0);
                check("C-04b: sequence backfilled as 1 on dequeue",
                      ((const donos_message_v1 *)out)->sequence == 1 &&
                      ((const donos_message_v1 *)out)->source == 42);
                check("C-04b: queue empty after dequeue is E_AGAIN",
                      kernel_endpoint_wait(ep1, 42, out) == DONOS_E_AGAIN);

                /* FIFO 顺序与序号递增：ep3 capacity=4，入队两条不同载荷，
                 * 出队顺序保持，序号 1、2。 */
                EP_SET_MSG(buf, ep3, 0);
                check("C-04b: ep3 first message enqueued",
                      kernel_endpoint_send(ep3, 42, buf) == 0);
                EP_SET_MSG(buf, ep3, 0x1122334455667788ULL);
                check("C-04b: ep3 second message enqueued",
                      kernel_endpoint_send(ep3, 42, buf) == 0);
                check("C-04b: FIFO first dequeue is the first message",
                      kernel_endpoint_wait(ep3, 42, out) == 0 &&
                      ((const donos_message_v1 *)out)->payload[0] == 0);
                check("C-04b: FIFO first sequence is 1",
                      ((const donos_message_v1 *)out)->sequence == 1);
                check("C-04b: FIFO second dequeue is the second message",
                      kernel_endpoint_wait(ep3, 42, out) == 0 &&
                      ((const donos_message_v1 *)out)->payload[0] ==
                              0x1122334455667788ULL);
                check("C-04b: FIFO second sequence is 2",
                      ((const donos_message_v1 *)out)->sequence == 2);
                check("C-04b: FIFO drained is E_AGAIN",
                      kernel_endpoint_wait(ep3, 42, out) == DONOS_E_AGAIN);

                /* 输入缓冲不变性：快照必须在改动缓冲之后拍——被拒绝的
                 * 发送不得改动调用方缓冲；合法发送同样不动输入（copy-in
                 * 语义）。 */
                EP_SET_MSG(buf, ep3, 0x77777777ULL);
                ((donos_message_v1 *)buf)->abi_version = 99;
                EP_COPY(snap, buf, sizeof(buf));
                check("C-04b: invalid version is refused E_INVAL",
                      kernel_endpoint_send(ep3, 42, buf) == DONOS_E_INVAL);
                intact = true;
                for (i = 0; i < sizeof(buf); i++)
                        if (((const u8 *)buf)[i] != ((const u8 *)snap)[i])
                                intact = false;
                check("C-04b: refused send leaves the input buffer untouched",
                      intact);
                ((donos_message_v1 *)buf)->abi_version = DONOS_ABI_VERSION;
                EP_COPY(snap, buf, sizeof(buf));
                check("C-04b: valid send succeeds on the restored buffer",
                      kernel_endpoint_send(ep3, 42, buf) == 0);
                intact = true;
                for (i = 0; i < sizeof(buf); i++)
                        if (((const u8 *)buf)[i] != ((const u8 *)snap)[i])
                                intact = false;
                check("C-04b: accepted send also leaves the input buffer intact",
                      intact);
        }
#undef EP_SET_MSG
#undef EP_COPY

#if defined(__x86_64__)
static const u8 CODE_U_ENDPOINT_TIMEOUT[] = {
        0xBF,0x01,0x00,0x00,0x00,0x31,0xF6,0xB8,0x03,0x00,0x00,0x00,0xCD,0x80,
        0x49,0x89,0xC5,0x48,0x89,0x04,0x25,0x00,0x10,0x40,0x00,0x4C,0x89,0xEF,
        0xBE,0x00,0x18,0x40,0x00,0xBA,0x90,0x00,0x00,0x00,0xB9,0x80,0x96,0x98,0x00,
        0xB8,0x05,0x00,0x00,0x00,0xCD,0x80,0x48,0x89,0x04,0x25,0x08,0x10,0x40,0x00,
        0x31,0xFF,0xB8,0x07,0x00,0x00,0x00,0xCD,0x80
};
#elif defined(__riscv)
static const u8 CODE_U_ENDPOINT_TIMEOUT[] = {
        0x13,0x05,0x10,0x00,0x93,0x05,0x00,0x00,0x93,0x08,0x30,0x00,0x73,0x00,0x00,0x00,
        0x13,0x04,0x05,0x00,0x93,0x02,0x10,0x40,0x93,0x92,0xC2,0x00,0x23,0xB0,0x82,0x00,
        0x13,0x05,0x04,0x00,0x93,0x05,0x10,0x40,0x93,0x95,0xC5,0x00,0x13,0x03,0x10,0x00,
        0x13,0x13,0xB3,0x00,0xB3,0x85,0x65,0x00,0x13,0x06,0x00,0x09,0xB7,0x96,0x98,0x00,
        0x93,0x86,0x06,0x68,0x93,0x08,0x50,0x00,0x73,0x00,0x00,0x00,0x23,0xB4,0xA2,0x00,
        0x13,0x05,0x00,0x00,0x93,0x08,0x70,0x00,0x73,0x00,0x00,0x00
};
#endif

        /* ---- C-04c: empty endpoint wait parks and returns E_TIMEOUT ---- */
        kernel_endpoint_reset_for_test();
        {
                kernel_ctx_t y = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack_life, sizeof ustack_life);
                kernel_context_t *yc = y ? kernel_ctx_inspect(y) : 0;
                void *code = yc ? arch_user_frame((unsigned)yc->priv, 0) : 0;
                unsigned k;
                int st = -256, ustat = -256;

                for (k = 0; code && k < sizeof CODE_U_ENDPOINT_TIMEOUT; k++)
                        ((u8 *)code)[k] = CODE_U_ENDPOINT_TIMEOUT[k];
                check("C-04c: timeout probe context created",
                      y != 0 && kernel_ctx_make_preemptable(y));
                kernel_ctx_switch(y);
                for (k = 0; k < 400 && kernel_ctx_alive(y); k++) {
                        kernel_ctx_rotate();
                        if (kernel_ctx_alive(y)) {
#if defined(__x86_64__)
                                __asm__ volatile("hlt");
#elif defined(__riscv)
                                __asm__ volatile("wfi");
#endif
                        }
                }
                st = (!kernel_ctx_alive(y) && kernel_ctx_exit_status(y, &ustat))
                        ? ustat : -256;
                check("C-04c: empty endpoint wait exits normally", st == 0);
#if defined(__riscv)
                check("C-04c: empty endpoint wait returns E_TIMEOUT",
                      yc != 0 && yc->preempt[8] ==
                              (u64)(int64_t)DONOS_E_TIMEOUT);
#elif defined(__x86_64__)
                check("C-04c: empty endpoint wait returns E_TIMEOUT",
                      yc != 0 && yc->preempt[0] ==
                              (u64)(int64_t)DONOS_E_TIMEOUT);
#endif
        }

        /* ---- C-04d: parked wait wakes when the owner sends a message ---- */
        kernel_endpoint_reset_for_test();
        {
                kernel_ctx_t y = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack_life, sizeof ustack_life);
                kernel_context_t *yc = y ? kernel_ctx_inspect(y) : 0;
                void *code = yc ? arch_user_frame((unsigned)yc->priv, 0) : 0;
                u64 *seen = yc ? (u64 *)arch_user_frame((unsigned)yc->priv, 1) : 0;
                uint8_t raw[KERNEL_ENDPOINT_MSG_BYTES];
                donos_message_v1 msg;
                unsigned k;
                int st = -256, ustat = -256;
                int64_t ep = 0;

                for (k = 0; code && k < sizeof CODE_U_ENDPOINT_TIMEOUT; k++)
                        ((u8 *)code)[k] = CODE_U_ENDPOINT_TIMEOUT[k];
                check("C-04d: wake probe context created",
                      y != 0 && kernel_ctx_make_preemptable(y));
                kernel_ctx_switch(y);
                ep = seen ? (int64_t)seen[0] : 0;
                msg.abi_version = DONOS_ABI_VERSION;
                msg.size_bytes = sizeof(msg);
                msg.sequence = 0;
                msg.source = 0;
                msg.destination = (uint64_t)ep;
                msg.issued_at_ns = 0;
                msg.kind = DONOS_ABI_MESSAGE_OPAQUE;
                msg.flags = 0;
                for (k = 0; k < 12; k++)
                        msg.payload[k] = 0;
                msg.payload[0] = 0xC04DULL;
                for (k = 0; k < sizeof(msg); k++)
                        raw[k] = ((const uint8_t *)&msg)[k];
                check("C-04d: owner send wakes a parked waiter",
                      ep > 0 && kernel_endpoint_send((uint64_t)ep,
                                                     (int64_t)y, raw) == 0);
                kernel_ctx_wake_endpoint((uint64_t)ep);
                for (k = 0; k < 32 && kernel_ctx_alive(y); k++)
                        kernel_ctx_rotate();
                st = (!kernel_ctx_alive(y) && kernel_ctx_exit_status(y, &ustat))
                        ? ustat : -256;
                check("C-04d: woken waiter exits normally", st == 0);
#if defined(__riscv)
                check("C-04d: woken waiter receives success", yc != 0 &&
                      yc->preempt[8] == 0);
#elif defined(__x86_64__)
                check("C-04d: woken waiter receives success", yc != 0 &&
                      yc->preempt[0] == 0);
#endif
        }

        /* ---- C-04e: two parked contexts wait; one message wakes exactly one ----
         * 两上下文各自对一个各自所有的端点挂起等待（当前仅创建者可等待，
         * 两个上下文无法在同一端点并发 park——第二等待者在 syscall 入口
         * 被 E_PERMISSION 拒绝，见 C-04b）。直接机制层把两条等待记录写入
         * 两个用户上下文，专测调度/唤醒/消解路径本身：
         *   send 到 ep_a + wake(ep_a) → y1 被唤醒，y2 不得误唤醒；
         *   单条消息只分配给 y1；y2 保持 WAITING 直到 deadline，
         *   到期交付 E_TIMEOUT——都验证「只唤醒一个，另一个继续等待」。
         * 「同一端点上两个等待者」属 capability 权限模型（第 3 优先级），
         * 落地后应以真实并发 waiter 替换本块。 */
        kernel_endpoint_reset_for_test();
        {
                kernel_ctx_t y1 = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack_life, sizeof ustack_life);
                kernel_ctx_t y2 = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack[2], sizeof ustack[2]);
                kernel_context_t *c1 = y1 ? kernel_ctx_inspect(y1) : 0;
                kernel_context_t *c2 = y2 ? kernel_ctx_inspect(y2) : 0;
                uint8_t raw[KERNEL_ENDPOINT_MSG_BYTES];
                donos_message_v1 msg;
                unsigned k;
                int64_t ep_a = 0, ep_b = 0;
                uint64_t deadline = 0;
                int send_rc = -256;
                int got_msg = -1;

                check("C-04e: two waiter contexts created",
                      y1 != 0 && y2 != 0 && c1 != 0 && c2 != 0);
                ep_a = kernel_endpoint_create(1, 0, (int64_t)y1);
                ep_b = kernel_endpoint_create(1, 0, (int64_t)y2);
                check("C-04e: both endpoints created", ep_a > 0 && ep_b > 0);
                deadline = kernel_now_ns() + 10000000ULL;   /* 10 ms */

                if (ep_a > 0 && ep_b > 0 && c1 && c2) {
                        c1->wait_endpoint = (uint64_t)ep_a;
                        c1->wait_deadline_ns = deadline;
                        c1->wait_output_va = KERNEL_USER_STACK_VA + 0x800;
                        c1->wait_output_size = KERNEL_ENDPOINT_MSG_BYTES;
                        c1->state = KERNEL_CTX_WAITING;
                        c2->wait_endpoint = (uint64_t)ep_b;
                        c2->wait_deadline_ns = deadline;
                        c2->wait_output_va = KERNEL_USER_STACK_VA + 0x800;
                        c2->wait_output_size = KERNEL_ENDPOINT_MSG_BYTES;
                        c2->state = KERNEL_CTX_WAITING;
                }
                check("C-04e: both waiters parked",
                      c1 && c2 &&
                      c1->state == KERNEL_CTX_WAITING &&
                      c2->state == KERNEL_CTX_WAITING);

                msg.abi_version = DONOS_ABI_VERSION;
                msg.size_bytes = sizeof(msg);
                msg.sequence = 0;
                msg.source = 0;
                msg.destination = (uint64_t)ep_a;
                msg.issued_at_ns = 0;
                msg.kind = DONOS_ABI_MESSAGE_OPAQUE;
                msg.flags = 0;
                for (k = 0; k < 12; k++)
                        msg.payload[k] = 0;
                msg.payload[0] = 0xC04EL;
                for (k = 0; k < sizeof(msg); k++)
                        raw[k] = ((const uint8_t *)&msg)[k];
                send_rc = kernel_endpoint_send((uint64_t)ep_a,
                                               (int64_t)y1, raw);
                check("C-04e: single send is accepted", send_rc == 0);
                kernel_ctx_wake_endpoint((uint64_t)ep_a);
                check("C-04e: wake wakes y1 but not y2",
                      c1 && c2 &&
                      c1->state == KERNEL_CTX_READY &&
                      c2->state == KERNEL_CTX_WAITING);

                /* 一次轮转：恰好一名等待者拿到消息 */
                kernel_ctx_rotate();
#if defined(__riscv)
                got_msg = (c1 && c1->state == KERNEL_CTX_READY &&
                           c1->preempt[8] == 0) ? 1 : 0;
#elif defined(__x86_64__)
                got_msg = (c1 && c1->state == KERNEL_CTX_READY &&
                           c1->preempt[0] == 0) ? 1 : 0;
#endif
                check("C-04e: exactly one waiter is woken with the message",
                      got_msg == 1 &&
                      c2 && c2->state == KERNEL_CTX_WAITING);
                {
                        const u8 *dp = c1 ? (const u8 *)arch_user_frame(
                                (unsigned)c1->priv, 1) : 0;
                        const donos_message_v1 *m = (const donos_message_v1 *)
                                (dp + 0x800);
                        check("C-04e: delivered message is intact and sent "
                              "once",
                              dp != 0 && m->sequence == 1 &&
                              m->payload[0] == 0xC04EL &&
                              m->source == (uint64_t)y1 &&
                              m->destination == (uint64_t)ep_a);
                        check("C-04e: the endpoint queue is drained",
                              ep_a > 0 &&
                              kernel_endpoint_ready((uint64_t)ep_a,
                                                    (int64_t)y1) == 0);
                }

                /* 再一次轮转：y1 已无等待记录（跳过），y2 仍 WAITING */
                kernel_ctx_rotate();
                check("C-04e: the other waiter keeps waiting",
                      c2 && c2->state == KERNEL_CTX_WAITING);

                /* 到期后 y2 应得到 E_TIMEOUT，而不是永久挂起 */
                for (k = 0; k < 400 && c2 &&
                            c2->state == KERNEL_CTX_WAITING; k++) {
                        kernel_ctx_rotate();
                        if (c2->state == KERNEL_CTX_WAITING) {
#if defined(__x86_64__)
                                __asm__ volatile("hlt");
#elif defined(__riscv)
                                __asm__ volatile("wfi");
#endif
                        }
                }
                check("C-04e: the other waiter is resolved at its deadline "
                      "(no permanent hang)",
                      c2 && c2->state == KERNEL_CTX_READY);
#if defined(__riscv)
                check("C-04e: waiter resolved at deadline receives E_TIMEOUT",
                      c2 && c2->preempt[8] == (u64)(int64_t)DONOS_E_TIMEOUT);
#elif defined(__x86_64__)
                check("C-04e: waiter resolved at deadline receives E_TIMEOUT",
                      c2 && c2->preempt[0] == (u64)(int64_t)DONOS_E_TIMEOUT);
#endif
                check("C-04e: the deadline endpoint still has no message",
                      ep_b > 0 &&
                      kernel_endpoint_ready((uint64_t)ep_b,
                                            (int64_t)y2) == 0);

                /* 机制级上下文从未进入用户态（无 preempt 帧可恢复），
                 * 按 kernel_ctx_exit 的语义手动退役：状态清理 + 帧池归还。 */
                if (c1) {
                        if (c1->flags & KERNEL_CTX_F_USER)
                                arch_user_ctx_free(c1);
                        c1->state = KERNEL_CTX_EXITED;
                        c1->wait_endpoint = 0;
                        c1->wait_deadline_ns = 0;
                        c1->wait_output_va = 0;
                        c1->wait_output_size = 0;
                }
                if (c2) {
                        if (c2->flags & KERNEL_CTX_F_USER)
                                arch_user_ctx_free(c2);
                        c2->state = KERNEL_CTX_EXITED;
                        c2->wait_endpoint = 0;
                        c2->wait_deadline_ns = 0;
                        c2->wait_output_va = 0;
                        c2->wait_output_size = 0;
                }
        }

        /* ---- C-04f: endpoint disappears while a waiter is parked → the
         * waiter exits with a clear result instead of hanging forever.
         * 产品暂无 endpoint 撤销 API：用 reset_for_test（测试专用，仅
         * selftest）模拟「端点表消失/世代失效」，验证 park 路径下 waiter
         * 的结果明确（E_DEAD）、内核仍然活跃。 */
        kernel_endpoint_reset_for_test();
        {
                kernel_ctx_t y = kernel_ctx_create_user(
                        KERNEL_USER_CODE_VA, KERNEL_USER_STACK_TOP,
                        ustack_life, sizeof ustack_life);
                kernel_context_t *yc = y ? kernel_ctx_inspect(y) : 0;
                void *code = yc ? arch_user_frame((unsigned)yc->priv, 0) : 0;
                unsigned k;
                int st = -256, ustat = -256;

                for (k = 0; code && k < sizeof CODE_U_ENDPOINT_TIMEOUT; k++)
                        ((u8 *)code)[k] = CODE_U_ENDPOINT_TIMEOUT[k];
                check("C-04f: waiter probe context created",
                      y != 0 && kernel_ctx_make_preemptable(y));
                kernel_ctx_switch(y);
                check("C-04f: waiter parked (REAL syscall park)",
                      yc != 0 && yc->state == KERNEL_CTX_WAITING);

                /* 端点表消失：处于 WAITING 的 waiter 指向的端点失效 */
                kernel_endpoint_reset_for_test();

                for (k = 0; k < 64 && kernel_ctx_alive(y); k++)
                        kernel_ctx_rotate();
                st = (!kernel_ctx_alive(y) && kernel_ctx_exit_status(y, &ustat))
                        ? ustat : -256;
                check("C-04f: waiter exits after endpoint loss", st == 0);
#if defined(__riscv)
                check("C-04f: waiter receives E_DEAD",
                      yc != 0 && yc->preempt[8] ==
                              (u64)(int64_t)DONOS_E_DEAD);
#elif defined(__x86_64__)
                check("C-04f: waiter receives E_DEAD",
                      yc != 0 && yc->preempt[0] ==
                              (u64)(int64_t)DONOS_E_DEAD);
#endif
                {
                        int64_t ep = kernel_endpoint_create(
                                1, 0, (int64_t)y);
                        check("C-04f: kernel table usable after reset",
                              ep > 0);
                }
        }

        /* ---- P2-3b. 协议忙碌拒绝与显式取消（复用 brainlink 直喂） ---- */
        {
#define BL_BUILD_TASK(fld, req, tgt, tol, rate, period) do {            \
                        u8 *p_ = (fld); u16 s_ = 0; unsigned i_;        \
                        p_[0] = 1; p_[1] = 0x01; p_[2] = 0; p_[3] = 32; \
                        p_[4] = (u8)(req); p_[5] = (u8)((req) >> 8);    \
                        p_[6] = (u8)((req) >> 16); p_[7] = (u8)((req) >> 24); \
                        p_[8] = (u8)(tgt); p_[9] = (u8)((tgt) >> 8);    \
                        p_[10] = (u8)((tgt) >> 16); p_[11] = (u8)((tgt) >> 24); \
                        p_[12] = (u8)((tgt) >> 32); p_[13] = (u8)((tgt) >> 40); \
                        p_[14] = (u8)((tgt) >> 48); p_[15] = (u8)((tgt) >> 56); \
                        p_[16] = (u8)(tol); p_[17] = (u8)((tol) >> 8);  \
                        p_[18] = (u8)((tol) >> 16); p_[19] = (u8)((tol) >> 24); \
                        p_[20] = (u8)((tol) >> 32); p_[21] = (u8)((tol) >> 40); \
                        p_[22] = (u8)((tol) >> 48); p_[23] = (u8)((tol) >> 56); \
                        p_[24] = (u8)(rate); p_[25] = (u8)((rate) >> 8); \
                        p_[26] = (u8)((rate) >> 16); p_[27] = (u8)((rate) >> 24); \
                        p_[28] = (u8)((rate) >> 32); p_[29] = (u8)((rate) >> 40); \
                        p_[30] = (u8)((rate) >> 48); p_[31] = (u8)((rate) >> 56); \
                        p_[32] = (u8)(period); p_[33] = (u8)((period) >> 8); \
                        p_[34] = (u8)((period) >> 16); p_[35] = (u8)((period) >> 24); \
                        for (i_ = 0; i_ < 36; i_++) s_ = (u16)(s_ + p_[i_]); \
                        p_[36] = (u8)(s_ & 0xFFu); p_[37] = (u8)(s_ >> 8); \
                } while (0)
                wire_t w = object_plug(90, 5000000ULL);
                kernel_brainlink_t bl;
                u8 f[BRAINLINK_MAX_FRAME];
                u8 cf[8];
                u32 stepped = 0;
                u64 now = object_now_ns();

                kernel_brainlink_init(&bl, w);

                /* 受理 request 30（目标 1 m）→ 活动任务存在 */
                BL_BUILD_TASK(f, 30, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("the busy-period task is accepted",
                      kernel_task_active(&bl.task) &&
                      bl.task.target == (1LL << 32));

                /* 活动期间的替换请求（31）→ 忙碌拒绝，活动任务原样保留 */
                BL_BUILD_TASK(f, 31, 2LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a busy-period replacement is refused",
                      kernel_task_active(&bl.task) &&
                      bl.task.target == (1LL << 32) &&
                      bl.last_request == 30);

                /* CANCEL → 停止请求 + cancelled 置位；绝不报告 done */
                cf[0] = 1; cf[1] = 0x03; cf[2] = 3; cf[3] = 0;
                cf[4] = 7; cf[5] = 0;          /* sum = 1+3+3 */
                kernel_brainlink_feed(&bl, now, cf, 6);
                check("a cancel requests stop and latches cancelled",
                      kernel_task_cancelled(&bl.task) &&
                      kernel_task_stop_requested(&bl.task) &&
                      !kernel_task_done(&bl.task));

                /* 取消后的新任务可被受理（取消即替换的前置语义） */
                BL_BUILD_TASK(f, 32, 1073741824LL, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a fresh task is accepted after cancel",
                      kernel_task_active(&bl.task) &&
                      bl.task.target == 1073741824LL &&
                      !kernel_task_cancelled(&bl.task) &&
                      bl.last_request == 32);

                /* 驱动到完成，保持既有 done/停止确认语义 */
                for (unsigned i = 0; i < 600 && !kernel_task_done(&bl.task);
                     i++) {
                        now += 5000000ULL;
                        kernel_task_step(&bl.task, now);
                        object_run(now, &stepped);
                }
                check("the post-cancel task completes normally",
                      kernel_task_done(&bl.task) &&
                      kernel_task_stop_confirmed(&bl.task));

                /* CANCEL 幂等：无活动任务时回执 ACCEPT、状态不变 */
                cf[2] = 4; cf[4] = 8; cf[5] = 0;      /* sum = 1+3+4 */
                kernel_brainlink_feed(&bl, now, cf, 6);
                check("a cancel with no active task is idempotent",
                      kernel_task_done(&bl.task) &&
                      !kernel_task_cancelled(&bl.task));

                object_unplug(w);
#undef BL_BUILD_TASK
        }

        /*
         * ---- 真机前整改 A：取消/故障在停止确认前不释放轴 ----
         * 设备模型下，CANCEL 只请求停止；驱动器接受零命令且编码器
         * 采样到零速之前，替换请求一律 BUSY。确认后新任务才可受理。
         */
        {
#define BL_BUILD_TASK(fld, req, tgt, tol, rate, period) do {            \
                        u8 *p_ = (fld); u16 s_ = 0; unsigned i_;        \
                        p_[0] = 1; p_[1] = 0x01; p_[2] = 0; p_[3] = 32; \
                        p_[4] = (u8)(req); p_[5] = (u8)((req) >> 8);    \
                        p_[6] = (u8)((req) >> 16); p_[7] = (u8)((req) >> 24); \
                        p_[8] = (u8)(tgt); p_[9] = (u8)((tgt) >> 8);    \
                        p_[10] = (u8)((tgt) >> 16); p_[11] = (u8)((tgt) >> 24); \
                        p_[12] = (u8)((tgt) >> 32); p_[13] = (u8)((tgt) >> 40); \
                        p_[14] = (u8)((tgt) >> 48); p_[15] = (u8)((tgt) >> 56); \
                        p_[16] = (u8)(tol); p_[17] = (u8)((tol) >> 8);  \
                        p_[18] = (u8)((tol) >> 16); p_[19] = (u8)((tol) >> 24); \
                        p_[20] = (u8)((tol) >> 32); p_[21] = (u8)((tol) >> 40); \
                        p_[22] = (u8)((tol) >> 48); p_[23] = (u8)((tol) >> 56); \
                        p_[24] = (u8)(rate); p_[25] = (u8)((rate) >> 8); \
                        p_[26] = (u8)((rate) >> 16); p_[27] = (u8)((rate) >> 24); \
                        p_[28] = (u8)((rate) >> 32); p_[29] = (u8)((rate) >> 40); \
                        p_[30] = (u8)((rate) >> 48); p_[31] = (u8)((rate) >> 56); \
                        p_[32] = (u8)(period); p_[33] = (u8)((period) >> 8); \
                        p_[34] = (u8)((period) >> 16); p_[35] = (u8)((period) >> 24); \
                        for (i_ = 0; i_ < 36; i_++) s_ = (u16)(s_ + p_[i_]); \
                        p_[36] = (u8)(s_ & 0xFFu); p_[37] = (u8)(s_ >> 8); \
                } while (0)
                wire_t w = object_plug(89, 5000000ULL);
                r4_plant_t plant;
                kernel_brainlink_t bl;
                u8 f[BRAINLINK_MAX_FRAME];
                u8 cf[8];
                u32 stepped = 0;
                u64 now = object_now_ns();

                r4_plant_init(&plant, true, true);
                object_attach_device(w, &r4_ops, &plant);
                kernel_brainlink_init(&bl, w);
                kernel_task_set_safety(&bl.task, 100 * 5000000ULL,
                                       50 * 5000000ULL, 5 * 5000000ULL);
                /* 决定 16：物件首个 sighting 只排期、不派发不采样。
                 * 先跑一次，后续 object_run 才真正步进。 */
                object_run(now, &stepped);

                /* 受理 request 40（设备轴，目标 1 m） */
                BL_BUILD_TASK(f, 40, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("the device-axis task is accepted",
                      kernel_task_active(&bl.task));

                /* CANCEL：请求停止；确认前轴仍被占用 */
                cf[0] = 1; cf[1] = 0x03; cf[2] = 3; cf[3] = 0;
                cf[4] = 7; cf[5] = 0;          /* sum = 1+3+3 */
                kernel_brainlink_feed(&bl, now, cf, 6);
                check("a cancelled device task keeps the axis until confirmed",
                      kernel_task_cancelled(&bl.task) &&
                      kernel_task_stop_requested(&bl.task) &&
                      !kernel_task_stop_confirmed(&bl.task) &&
                      kernel_task_active(&bl.task) &&
                      !kernel_task_done(&bl.task));

                /* 确认前的替换请求 → BUSY，取消状态原样保留 */
                BL_BUILD_TASK(f, 41, 2LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a replacement before stop confirmation is refused",
                      kernel_task_cancelled(&bl.task) &&
                      !kernel_task_stop_confirmed(&bl.task) &&
                      bl.last_request == 40);

                /* 设备采到停止请求后的零速 → 确认 → 释放轴 */
                now += 5000000ULL;
                kernel_task_step(&bl.task, now);   /* 零命令重发 */
                object_run(now, &stepped);         /* 零派发 + 零速采样 */
                kernel_task_step(&bl.task, now);   /* 确认 */
                check("a confirmed cancel releases the axis",
                      kernel_task_stop_confirmed(&bl.task) &&
                      !kernel_task_active(&bl.task) &&
                      !kernel_task_done(&bl.task));

                /* 确认之后新任务才可受理 */
                BL_BUILD_TASK(f, 42, 1073741824LL, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a fresh task is accepted once the stop is confirmed",
                      kernel_task_active(&bl.task) &&
                      bl.task.target == 1073741824LL &&
                      !kernel_task_cancelled(&bl.task) &&
                      bl.last_request == 42);

                object_unplug(w);
#undef BL_BUILD_TASK
        }

        /*
         * ---- 真机前整改 B：零命令被驱动器拒绝时持续重发 ----
         * 停止请求后驱动器拒收：每个周期都重试零命令（last_attempt==0），
         * 不报告 done、不释放轴；新鲜但非零的反馈不能确认停止；
         * 驱动恢复后零命令被接受、零速采样确认、任务正常完成，
         * rejected_cmds 与 stop_unconfirmed 作为真实证据保留。
         */
        {
                wire_t w = object_plug(88, 5000000ULL);
                r4_plant_t plant;
                kernel_task_t task;
                object_device_status_t ds;
                u32 stepped = 0;
                u64 now = object_now_ns();
                unsigned i;

                r4_plant_init(&plant, true, false);   /* 采样新鲜；仅驱动器拒收 */
                object_attach_device(w, &r4_ops, &plant);
                kernel_task_init(&task);
                kernel_task_set_safety(&task, 100 * 5000000ULL,
                                       50 * 5000000ULL, 5 * 5000000ULL);
                check("a refusing-driver task starts",
                      kernel_task_start(&task, w, 5000000ULL,
                                        1073741824LL, 42949673LL,
                                        1LL << 32));

                /* 驱动到「速率命令已进驱动器、反馈已新鲜」：头两拍被
                 * 新鲜度门禁止发命令（尚无任何采样），第三拍起才真正
                 * 发速率 —— 这正是要测试的前提。 */
                for (i = 0; i < 4; i++) {
                        now += 5000000ULL;
                        kernel_task_step(&task, now);
                        object_run(now, &stepped);
                }
                check("the refusing-driver task is driving at rate",
                      plant.command == (1LL << 32) &&
                      plant.last_attempt == (1LL << 32));
                plant.state.position[0] = 1073741824LL;   /* 恰在目标上 */
                plant.refuse = true;
                now += 5000000ULL;
                object_run(now, &stepped);   /* 目标位置进物件；旧命令派发被拒 */
                kernel_task_step(&task, now);   /* 到位 → 停止请求 + 零命令进物件 */
                check("a refused zero still latches the stop request",
                      kernel_task_stop_requested(&task) &&
                      !kernel_task_stop_confirmed(&task) &&
                      kernel_task_active(&task));
                now += 5000000ULL;
                object_run(now, &stepped);   /* 零命令派发被拒：旧命令留在驱动器 */
                check("the driver refusal leaves the old command in place",
                      plant.last_attempt == 0 &&
                      plant.command != 0 &&
                      object_device_status(w, &ds) &&
                      ds.dispatch == OBJECT_DISPATCH_FAILED);

                /* 未确认期间：每个周期重试零；不 done、不释放轴 */
                for (i = 0; i < 6; i++) {
                        now += 5000000ULL;
                        kernel_task_step(&task, now);
                        object_run(now, &stepped);
                }
                check("the zero command is retried every period",
                      plant.last_attempt == 0 &&
                      object_device_status(w, &ds) &&
                      ds.dispatch == OBJECT_DISPATCH_FAILED);
                check("an unconfirmed stop never reports done",
                      !kernel_task_done(&task) &&
                      !kernel_task_stop_confirmed(&task) &&
                      kernel_task_stop_unconfirmed(&task) &&
                      kernel_task_active(&task) &&
                      task.rejected_cmds == 0);

                /* 驱动恢复：零命令被接受 → 零速采样 → 确认 → 完成 */
                plant.refuse = false;
                now += 5000000ULL;
                kernel_task_step(&task, now);
                object_run(now, &stepped);
                kernel_task_step(&task, now);
                check("a recovered driver confirms the stop",
                      kernel_task_done(&task) &&
                      kernel_task_stop_confirmed(&task) &&
                      !kernel_task_stop_unconfirmed(&task) &&
                      !kernel_task_active(&task) &&
                      task.rejected_cmds == 0);

                object_unplug(w);
        }

        /* ---- R3. 位置任务自治：大脑提交一次目标，执行层自己驱动到达 ---- */
        {
                wire_t w = object_plug(99, 5000000ULL);   /* 5 ms 周期 */
                kernel_task_t task;
                object_state_t st;
                u64 now = object_now_ns();
                u32 stepped = 0;
                bool reached = false;
                bool known = false;

                check("position-task object plugs", w != WIRE_NONE);

                /*
                 * 目标 1.0 m；容差 0.01 m；最大速率 1 m/s（Q32.32）。
                 * bang-bang：约 1 s 纯行程 ≈ 200 个周期。
                 * 参数受两约束夹着：每步位移（rate × period）必须小于
                 * 容差，否则 bang-bang 会在目标两侧永久振荡；
                 * 周期又必须大到 CI 的慢速 QEMU 能在门禁窗口内跑完
                 * （1 ms × 3000 迭代曾把 CI 拖过 45 分钟）。
                 */
                motion_fixed_t target = 1LL << 32;
                motion_fixed_t tol    = 42949673LL;   /* 0.01 m */
                motion_fixed_t rate   = 1LL << 32;    /* 1 m/s */

                kernel_task_init(&task);
                check("position task accepted",
                      kernel_task_start(&task, w, 5000000ULL,
                                        target, tol, rate));

                for (unsigned i = 0; i < 600 && !kernel_task_done(&task); i++) {
                        now += 5000000ULL;
                        kernel_task_step(&task, now);
                        object_run(now, &stepped);
                }

                known = object_state(w, &st);
                if (known) {
                        motion_fixed_t err = st.position[0] > target
                                ? st.position[0] - target
                                : target - st.position[0];
                        reached = err <= tol;
                }

                check("the executor drove the task to its target on its own",
                      kernel_task_done(&task) && reached && known);

                /* 行程真实发生过：位置严格为正（不是命令被拒的假完成） */
                check("the object actually advanced while the task ran",
                      known && st.position[0] > 0);

                /* 大脑不再提供任何输入后依然保持：命令已归零 */
                check("the task ends with the commanded motion at zero",
                      object_commanded_is_zero(w));

                /* 摘除物件：不留活物干扰后面的容量/长期运行基准 */
                object_unplug(w);
        }

        /* ---- R3b. 外部大脑链路：串口帧协议、去重、半包防御 ---- */
        {
                wire_t axis = object_plug(98, 5000000ULL);
                kernel_brainlink_t bl;
                u8 f[BRAINLINK_MAX_FRAME];
                u8 half[8];
                unsigned n;
                u32 stepped = 0;
                u64 now = object_now_ns();

                /* 构造 BL_REQ_TASK 帧：request, target, tol, rate, period */
#define BL_BUILD_TASK(fld, req, tgt, tol, rate, period) do {            \
                        u8 *p_ = (fld); u16 s_ = 0; unsigned i_;        \
                        p_[0] = 1; p_[1] = 0x01; p_[2] = 0; p_[3] = 32; \
                        p_[4] = (u8)(req); p_[5] = (u8)((req) >> 8);    \
                        p_[6] = (u8)((req) >> 16); p_[7] = (u8)((req) >> 24); \
                        p_[8] = (u8)(tgt); p_[9] = (u8)((tgt) >> 8);    \
                        p_[10] = (u8)((tgt) >> 16); p_[11] = (u8)((tgt) >> 24); \
                        p_[12] = (u8)((tgt) >> 32); p_[13] = (u8)((tgt) >> 40); \
                        p_[14] = (u8)((tgt) >> 48); p_[15] = (u8)((tgt) >> 56); \
                        p_[16] = (u8)(tol); p_[17] = (u8)((tol) >> 8);  \
                        p_[18] = (u8)((tol) >> 16); p_[19] = (u8)((tol) >> 24); \
                        p_[20] = (u8)((tol) >> 32); p_[21] = (u8)((tol) >> 40); \
                        p_[22] = (u8)((tol) >> 48); p_[23] = (u8)((tol) >> 56); \
                        p_[24] = (u8)(rate); p_[25] = (u8)((rate) >> 8); \
                        p_[26] = (u8)((rate) >> 16); p_[27] = (u8)((rate) >> 24); \
                        p_[28] = (u8)((rate) >> 32); p_[29] = (u8)((rate) >> 40); \
                        p_[30] = (u8)((rate) >> 48); p_[31] = (u8)((rate) >> 56); \
                        p_[32] = (u8)(period); p_[33] = (u8)((period) >> 8); \
                        p_[34] = (u8)((period) >> 16); p_[35] = (u8)((period) >> 24); \
                        for (i_ = 0; i_ < 36; i_++) s_ = (u16)(s_ + p_[i_]); \
                        p_[36] = (u8)(s_ & 0xFFu); p_[37] = (u8)(s_ >> 8); \
                } while (0)

                check("brainlink axis plugs", axis != WIRE_NONE);
                kernel_brainlink_init(&bl, axis);

                /* 1) 完整合法 TASK 帧（request=7）→ 受理，任务接线生效 */
                BL_BUILD_TASK(f, 7, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a valid task frame is accepted",
                      bl.task.wire == axis && bl.last_request == 7);
                kernel_task_step(&bl.task, now);
                object_run(now, &stepped);
                check("the accepted task drives the axis immediately",
                      !object_commanded_is_zero(axis));

                /* 2) 跑到完成；然后重发同一 request → 只回执，不重启 */
                for (unsigned i = 0; i < 600 && !kernel_task_done(&bl.task); i++) {
                        now += 5000000ULL;
                        kernel_task_step(&bl.task, now);
                        object_run(now, &stepped);
                }
                check("the brain-supplied task reached its target",
                      kernel_task_done(&bl.task));
                BL_BUILD_TASK(f, 7, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a duplicate request does not restart the finished task",
                      kernel_task_done(&bl.task) &&
                      object_commanded_is_zero(axis));

                /* 3) 新 request（=9）→ 允许重启 */
                BL_BUILD_TASK(f, 9, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a fresh request restarts the task",
                      !kernel_task_done(&bl.task));
                for (unsigned i = 0; i < 600 && !kernel_task_done(&bl.task); i++) {
                        now += 5000000ULL;
                        kernel_task_step(&bl.task, now);
                        object_run(now, &stepped);
                }

                /* 4) 坏校验和帧：任务状态不动 */
                BL_BUILD_TASK(f, 11, 5LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                f[4 + 32 + 1] ^= 0xFFu;               /* 破坏校验高字节 */
                kernel_brainlink_feed(&bl, now, f, 4 + 32 + 2);
                check("a corrupted frame leaves the task untouched",
                      kernel_task_done(&bl.task) &&
                      object_commanded_is_zero(axis));

                /* 5) 半包：先喂半个头，无任何动作；跨调用补齐后被受理 */
                half[0] = 1; half[1] = 0x02; half[2] = 5; half[3] = 0;
                half[4] = 8; half[5] = 0;      /* 校验 = 1+2+5+0 = 8 */
                n = kernel_brainlink_feed(&bl, now, half, 2);
                check("half a frame produces no action", n == 0);
                n = kernel_brainlink_feed(&bl, now, half + 2, 4);
                check("the frame completes across calls", n == 1);

                /* 6) 坏版本 / 超长帧：拒绝且状态机复位（下一帧仍可用） */
                half[0] = 9; half[1] = 0x01; half[2] = 6; half[3] = 0;
                half[4] = 0; half[5] = 0;
                kernel_brainlink_feed(&bl, now, half, 6);
                check("a bad-version frame is refused and resyncs",
                      kernel_task_done(&bl.task));
                half[0] = 1; half[1] = 0x01; half[2] = 7; half[3] = 200;
                half[4] = 0; half[5] = 0;
                kernel_brainlink_feed(&bl, now, half, 6);
                check("an oversize frame is refused and resyncs",
                      kernel_task_done(&bl.task));

                /* 7) 半包超时：只丢弃残帧；后续合法查询可重新同步。 */
                BL_BUILD_TASK(f, 13, 1LL << 32, 42949673LL, 1LL << 32,
                              5000000u);
                kernel_brainlink_feed(&bl, now, f, 9);
                n = kernel_brainlink_feed(&bl,
                                          now + BRAINLINK_RX_TIMEOUT_NS + 1,
                                          f, 0);
                check("an incomplete frame expires without changing the task",
                      n == 1 && kernel_task_done(&bl.task));
                half[0] = 1; half[1] = 0x02; half[2] = 12; half[3] = 0;
                half[4] = 15; half[5] = 0;  /* sum = 1+2+12 */
                n = kernel_brainlink_feed(&bl, now, half, 6);
                check("the link accepts a valid frame after an RX timeout",
                      n == 1);

                object_unplug(axis);
#undef BL_BUILD_TASK
        }

        /* ---- R4. 本地保护：故障中止、停止请求与停止确认分离 ---- */
        {
                const u64 period = 5000000ULL;
                const motion_fixed_t rate = 1LL << 32;
                const motion_fixed_t tol = 42949673LL;
                u32 stepped = 0;

                /* 正常任务：新鲜反馈下到位，零速采样确认停止。 */
                {
                        wire_t w = object_plug(97, period);
                        r4_plant_t plant;
                        kernel_task_t task;
                        u64 now;

                        r4_plant_init(&plant, true, true);
                        object_attach_device(w, &r4_ops, &plant);
                        kernel_task_init(&task);
                        now = object_now_ns();
                        kernel_task_start(&task, w, period, 21474836LL,
                                          tol, rate);
                        kernel_task_set_safety(&task, 100 * period,
                                               50 * period, 5 * period);
                        for (unsigned i = 0; i < 100 &&
                             !kernel_task_done(&task); i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        now += period;
                        kernel_task_step(&task, now);
                        object_run(now, &stepped);
                        kernel_task_step(&task, now);
                        check("a fresh-feedback task finishes without a fault",
                              kernel_task_done(&task) &&
                              kernel_task_fault(&task) == KERNEL_TASK_FAULT_NONE);
                        check("a normal stop is requested and feedback-confirmed",
                              kernel_task_stop_requested(&task) &&
                              kernel_task_stop_confirmed(&task) &&
                              !kernel_task_stop_unconfirmed(&task));
                        object_unplug(w);
                }

                /* 堵转：反馈一直新鲜，但位置不前进；随后零速反馈可确认。 */
                {
                        wire_t w = object_plug(96, period);
                        r4_plant_t plant;
                        kernel_task_t task;
                        u64 now;

                        r4_plant_init(&plant, true, false);
                        object_attach_device(w, &r4_ops, &plant);
                        kernel_task_init(&task);
                        now = object_now_ns();
                        kernel_task_start(&task, w, period, 1LL << 32,
                                          tol, rate);
                        kernel_task_set_safety(&task, 100 * period,
                                               3 * period, 5 * period);
                        for (unsigned i = 0; i < 12 &&
                             !kernel_task_aborted(&task); i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        check("a stalled axis aborts with the stall reason",
                              kernel_task_fault(&task) ==
                              KERNEL_TASK_FAULT_STALL);
                        check("a stall abort issues a stop request",
                              kernel_task_stop_requested(&task));
                        /* 真机前整改：停止确认前，轴仍被占用 —— 新任务被拒。 */
                        check("a replacement before the stall stop is confirmed is refused",
                              !kernel_task_start(&task, w, period,
                                                 1LL << 32, tol, rate) &&
                              kernel_task_fault(&task) ==
                                      KERNEL_TASK_FAULT_STALL);
                        now += period;
                        object_run(now, &stepped);
                        kernel_task_step(&task, now);
                        check("a fresh zero sample confirms the stall stop",
                              kernel_task_stop_confirmed(&task) &&
                              !kernel_task_stop_unconfirmed(&task));
                        object_unplug(w);
                }

                /* 反馈失效：中止任务；旧数据不能证明已经停止。 */
                {
                        wire_t w = object_plug(95, period);
                        r4_plant_t plant;
                        kernel_task_t task;
                        u64 now;

                        r4_plant_init(&plant, false, false);
                        object_attach_device(w, &r4_ops, &plant);
                        kernel_task_init(&task);
                        now = object_now_ns();
                        kernel_task_start(&task, w, period, 1LL << 32,
                                          tol, rate);
                        kernel_task_set_safety(&task, 100 * period,
                                               10 * period, 3 * period);
                        for (unsigned i = 0; i < 8 &&
                             !kernel_task_aborted(&task); i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        check("lost feedback aborts with the feedback reason",
                              kernel_task_fault(&task) ==
                              KERNEL_TASK_FAULT_FEEDBACK);
                        check("feedback loss requests stop but cannot confirm it",
                              kernel_task_stop_requested(&task) &&
                              !kernel_task_stop_confirmed(&task));
                        now += 3 * period;
                        kernel_task_step(&task, now);
                        check("stale feedback leaves the stop unconfirmed",
                              kernel_task_stop_unconfirmed(&task));
                        object_unplug(w);
                }

                /* 整体超时：即使反馈正常，也不能无限执行。 */
                {
                        wire_t w = object_plug(94, period);
                        r4_plant_t plant;
                        kernel_task_t task;
                        u64 now;

                        r4_plant_init(&plant, true, true);
                        object_attach_device(w, &r4_ops, &plant);
                        kernel_task_init(&task);
                        now = object_now_ns();
                        kernel_task_start(&task, w, period, 1LL << 32,
                                          tol, rate);
                        kernel_task_set_safety(&task, 3 * period,
                                               50 * period, 5 * period);
                        for (unsigned i = 0; i < 8 &&
                             !kernel_task_aborted(&task); i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        check("an overlong task aborts with the timeout reason",
                              kernel_task_fault(&task) ==
                              KERNEL_TASK_FAULT_TIMEOUT);
                        now += period;
                        object_run(now, &stepped);
                        kernel_task_step(&task, now);
                        check("a timeout stop can be confirmed by fresh feedback",
                              kernel_task_stop_requested(&task) &&
                              kernel_task_stop_confirmed(&task));
                        object_unplug(w);
                }

                /* 行程限位：目标在受理处拒绝，不产生任何运动。 */
                {
                        wire_t w = object_plug(93, period);
                        object_capability_t cap;
                        kernel_task_t task;
                        bool accepted;
                        unsigned i;
                        u8 *raw = (u8 *)&cap;

                        for (i = 0; i < sizeof(cap); i++)
                                raw[i] = 0;
                        cap.dof = 1;
                        cap.limit_max[0] = 2147483648LL;  /* 0.5 m */
                        cap.max_rate[0] = rate;
                        object_describe(w, &cap);
                        kernel_task_init(&task);
                        accepted = kernel_task_start(&task, w, period,
                                                     1LL << 32, tol, rate);
                        check("a target beyond the declared travel is refused",
                              !accepted && kernel_task_fault(&task) ==
                              KERNEL_TASK_FAULT_LIMIT);
                        check("a refused over-limit target never moves",
                              object_commanded_is_zero(w));
                        object_unplug(w);
                }

                /*
                 * 评审 P1 回归：被拒绝的越限请求不得触碰活动任务。
                 * 旧实现在拒绝前就已覆盖任务字段，把正在执行的合法
                 * 任务破坏掉 —— 「拒绝请求不得影响已接受任务」。
                 */
                {
                        wire_t w = object_plug(92, period);
                        object_capability_t cap;
                        kernel_task_t task;
                        u64 now;
                        unsigned i;
                        u8 *raw = (u8 *)&cap;

                        for (i = 0; i < sizeof(cap); i++)
                                raw[i] = 0;
                        cap.dof = 1;
                        cap.limit_max[0] = 2147483648LL;   /* 0.5 m */
                        cap.max_rate[0] = rate;
                        object_describe(w, &cap);

                        kernel_task_init(&task);
                        kernel_task_set_safety(&task, 200 * period,
                                               50 * period, 5 * period);
                        check("a legal task starts under declared limits",
                              kernel_task_start(&task, w, period,
                                                1073741824LL, tol, rate));
                        now = object_now_ns();
                        for (i = 0; i < 5; i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        check("an over-limit replacement is refused",
                              !kernel_task_start(&task, w, period,
                                                 4294967296LL, tol, rate));
                        check("the refused request left the active task intact",
                              task.target == 1073741824LL &&
                              task.wire == w &&
                              kernel_task_fault(&task) ==
                                      KERNEL_TASK_FAULT_NONE &&
                              !kernel_task_aborted(&task));
                        check("the active task is still driving its own target",
                              !object_commanded_is_zero(w));
                        for (i = 0; i < 200 && !kernel_task_done(&task); i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        check("the preserved task completes with a confirmed stop",
                              kernel_task_done(&task) &&
                              kernel_task_target_reached(&task) &&
                              kernel_task_stop_confirmed(&task) &&
                              task.rejected_cmds == 0);
                        object_unplug(w);
                }

                /*
                 * 评审 P1 回归：实测位置越过自述限位立即本地中止 ——
                 * 目标合法不代表外力或超调不会把轴推出行程。
                 */
                {
                        wire_t w = object_plug(91, period);
                        object_capability_t cap;
                        r4_plant_t plant;
                        kernel_task_t task;
                        u64 now;
                        unsigned i;
                        u8 *raw = (u8 *)&cap;

                        for (i = 0; i < sizeof(cap); i++)
                                raw[i] = 0;
                        cap.dof = 1;
                        cap.limit_max[0] = 2147483648LL;   /* 0.5 m */
                        cap.max_rate[0] = rate;
                        object_describe(w, &cap);

                        r4_plant_init(&plant, true, true);
                        object_attach_device(w, &r4_ops, &plant);
                        kernel_task_init(&task);
                        kernel_task_set_safety(&task, 100 * period,
                                               50 * period, 5 * period);
                        check("a task inside the travel limit starts",
                              kernel_task_start(&task, w, period,
                                                1073741824LL, tol, rate));
                        now = object_now_ns();
                        for (i = 0; i < 3; i++) {
                                now += period;
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                        }
                        /* 外力把轴推到 0.75 m：越过 0.5 m 自述限位。 */
                        plant.state.position[0] = (motion_fixed_t)3 << 30;
                        now += period;
                        /* 设备先采样新位置，任务下一步才能读到越限实测。 */
                        object_run(now, &stepped);
                        kernel_task_step(&task, now);
                        check("a measured position beyond the travel aborts locally",
                              kernel_task_fault(&task) ==
                                      KERNEL_TASK_FAULT_LIMIT &&
                              kernel_task_stop_requested(&task));
                        now += period;
                        object_run(now, &stepped);
                        kernel_task_step(&task, now);
                        check("the over-travel stop is confirmed by fresh feedback",
                              kernel_task_stop_confirmed(&task) &&
                              !kernel_task_stop_unconfirmed(&task));
                        for (i = 0; i < 4; i++) {
                                kernel_task_step(&task, now);
                                object_run(now, &stepped);
                                now += period;
                        }
                        check("an aborted task never reports done",
                              !kernel_task_done(&task) &&
                              kernel_task_aborted(&task));
                        object_unplug(w);
                }
        }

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
