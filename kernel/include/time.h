/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DONOS_KERNEL_TIME_H
#define DONOS_KERNEL_TIME_H

#include <stdint.h>

/* 内核单调时间（纳秒），独立于 object_run()/object_now_ns()。 */
uint64_t kernel_now_ns(void);

#endif /* DONOS_KERNEL_TIME_H */
