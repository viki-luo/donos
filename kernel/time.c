/* SPDX-License-Identifier: GPL-2.0-only */
/* kernel/time.c — 内核单调时间抽象 */
#include "time.h"
#include "arch.h"

uint64_t kernel_now_ns(void)
{
        return arch_kernel_now_ns();
}
