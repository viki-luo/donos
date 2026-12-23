/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/syscall.h — 系统调用派发（机制层）
 *
 * ABI 契约见 docs/syscall-abi.md；结构布局见 include/donos/abi_v1.h。
 *
 * 本层职责：
 *   - 从架构入口接收已保存的寄存器位模式（不是用户指针解引用）；
 *   - 按调用号分派；
 *   - 把有符号返回码写回架构帧的返回寄存器。
 *
 * 本层**不**：校验用户指针（C-02）、检查能力（C-04）、实现端点队列
 * （IPC 阶段）。未实现的调用号返回 E_NOSYS，绝不假装成功。
 */
#ifndef DONOS_KERNEL_SYSCALL_H
#define DONOS_KERNEL_SYSCALL_H

#include <stdint.h>
#include "../../include/donos/abi_v1.h"

/*
 * 六个参数按 ABI 顺序。架构层负责从帧中提取。
 * 返回有符号 64 位：非负成功，负为 DONOS_E_*。
 */
int64_t kernel_syscall_dispatch(uint64_t nr, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6);

#define DONOS_E_BLOCKED ((int64_t)-100)

/* 自检用：最近一次调用的编号与返回码。 */
typedef struct {
        uint64_t last_nr;
        int64_t  last_ret;
        uint64_t calls;
        uint64_t nosys_calls;
} kernel_syscall_stats_t;
const kernel_syscall_stats_t *kernel_syscall_stats(void);

#endif
