/* SPDX-License-Identifier: GPL-2.0-only */
/* kernel/user_copy.c — checked user range and copy-in/copy-out */
#include "user_copy.h"
#include "user.h"

#include <stddef.h>

static bool range_math_ok(uint64_t va, uint64_t len)
{
        return len != 0 && va <= UINT64_MAX - len;
}

static bool page_ok(uint64_t page_va, unsigned access)
{
        bool code = page_va == KERNEL_USER_CODE_VA;
        bool stack = page_va == KERNEL_USER_STACK_VA;

        if (!code && !stack)
                return false;
        if ((access & KERNEL_USER_ACCESS_WRITE) && code)
                return false;
        return (access & (KERNEL_USER_ACCESS_READ | KERNEL_USER_ACCESS_WRITE)) != 0;
}

bool kernel_user_range_check(kernel_ctx_t ctx, uint64_t va, uint64_t len,
                             unsigned access)
{
        kernel_context_t *c;
        uint64_t end, page;

        if (ctx == 0 || !range_math_ok(va, len) ||
            (va & 7u) != 0 || (len & 7u) != 0 ||
            !(access & (KERNEL_USER_ACCESS_READ | KERNEL_USER_ACCESS_WRITE)))
                return false;
        end = va + len;
        if (va < KERNEL_USER_CODE_VA || end > KERNEL_USER_STACK_TOP)
                return false;

        c = kernel_ctx_inspect(ctx);
        if (!c || !(c->flags & KERNEL_CTX_F_USER) || c->priv == 0)
                return false;
        for (page = va & ~(KERNEL_USER_PAGE - 1u); page < end;
             page += KERNEL_USER_PAGE) {
                if (!page_ok(page, access))
                        return false;
                if (page > UINT64_MAX - KERNEL_USER_PAGE)
                        return false;
        }
        return true;
}

static uint8_t *page_alias(kernel_context_t *c, uint64_t page_va)
{
        unsigned which;

        if (page_va == KERNEL_USER_CODE_VA)
                which = 0;
        else if (page_va == KERNEL_USER_STACK_VA)
                which = 1;
        else
                return 0;
        return (uint8_t *)arch_user_frame((unsigned)c->priv, which);
}

bool kernel_copyin(kernel_ctx_t ctx, void *dst, uint64_t user_va, uint64_t len)
{
        kernel_context_t *c;
        uint8_t *out = (uint8_t *)dst;
        uint64_t pos;

        if (!dst || !kernel_user_range_check(ctx, user_va, len,
                                             KERNEL_USER_ACCESS_READ))
                return false;
        c = kernel_ctx_inspect(ctx);
        for (pos = 0; pos < len; pos++) {
                uint64_t va = user_va + pos;
                uint64_t page = va & ~(KERNEL_USER_PAGE - 1u);
                uint8_t *alias = page_alias(c, page);

                if (!alias)
                        return false;
                out[pos] = alias[va - page];
        }
        return true;
}

bool kernel_copyout(kernel_ctx_t ctx, uint64_t user_va, const void *src,
                    uint64_t len)
{
        kernel_context_t *c;
        const uint8_t *in = (const uint8_t *)src;
        uint64_t pos;

        if (!src || !kernel_user_range_check(ctx, user_va, len,
                                             KERNEL_USER_ACCESS_WRITE))
                return false;
        c = kernel_ctx_inspect(ctx);
        for (pos = 0; pos < len; pos++) {
                uint64_t va = user_va + pos;
                uint64_t page = va & ~(KERNEL_USER_PAGE - 1u);
                uint8_t *alias = page_alias(c, page);

                if (!alias)
                        return false;
                alias[va - page] = in[pos];
        }
        return true;
}
