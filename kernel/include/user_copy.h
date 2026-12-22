/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DONOS_KERNEL_USER_COPY_H
#define DONOS_KERNEL_USER_COPY_H

#include <stdint.h>
#include <stdbool.h>
#include "context.h"

#define KERNEL_USER_ACCESS_READ  0x1u
#define KERNEL_USER_ACCESS_WRITE 0x2u

/* Validate a complete user range, including overflow, alignment and page
 * permissions. The current C-02 address space has adjacent code and stack
 * pages; this API deliberately hides the pool alias from syscall code. */
bool kernel_user_range_check(kernel_ctx_t ctx, uint64_t va, uint64_t len,
                             unsigned access);

/* Copy helpers. copyin never writes user memory. copyout may partially write
 * before a later page check fails; callers must discard the whole output on
 * false, per ABI §5. */
bool kernel_copyin(kernel_ctx_t ctx, void *dst, uint64_t user_va, uint64_t len);
bool kernel_copyout(kernel_ctx_t ctx, uint64_t user_va, const void *src,
                    uint64_t len);

#endif /* DONOS_KERNEL_USER_COPY_H */
