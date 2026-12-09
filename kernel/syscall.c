/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/syscall.c — 系统调用派发（C-01 最小实现）
 *
 * C-01 只打通「无物理副作用」的路径：
 *   - sys_time_read（8）：返回执行层单调时钟（已有 object_now_ns）。
 *   - sys_yield（6）：C-01 为协作式，无其他可运行上下文时直接返回 0。
 *   - sys_exit（7）：标记当前上下文退出（见 kernel_ctx_exit）。
 *   其余（motion_apply/object_read/endpoint_*）返回 E_NOSYS：
 *   它们需要 C-02 用户指针校验、IPC 阶段端点队列、C-04 能力检查。
 *
 * 契约（executor-contract §5 C-01）：退出路径不触碰物件表。
 */
#include "syscall.h"
#include "context.h"

static kernel_syscall_stats_t stats;

const kernel_syscall_stats_t *kernel_syscall_stats(void)
{
        return &stats;
}

/* 由 base/object.c 提供：执行层单调时钟（纳秒）。 */
uint64_t object_now_ns(void);

static int64_t sys_time_read(void)
{
        uint64_t now = object_now_ns();
        if (now > (uint64_t)INT64_MAX)
                return DONOS_E_OVERFLOW;
        return (int64_t)now;
}

static int64_t sys_yield(void)
{
        /* C-01：协作式，无可切换上下文时立即返回。C-03 接入抢占。 */
        return 0;
}

static int64_t sys_exit(uint64_t status)
{
        /* 不返回；标记退出并切回引导上下文。 */
        kernel_ctx_exit((int)(int64_t)status);
        return 0;  /* 不可达 */
}

int64_t kernel_syscall_dispatch(uint64_t nr, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6)
{
        (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
        int64_t ret;

        stats.calls++;
        stats.last_nr = nr;

        switch (nr) {
        case DONOS_SYS_TIME_READ:
                ret = sys_time_read();
                break;
        case DONOS_SYS_YIELD:
                ret = sys_yield();
                break;
        case DONOS_SYS_EXIT:
                ret = sys_exit(a1);
                break;
        case DONOS_SYS_MOTION_APPLY:
        case DONOS_SYS_OBJECT_READ:
        case DONOS_SYS_ENDPOINT_CREATE:
        case DONOS_SYS_ENDPOINT_SEND:
        case DONOS_SYS_ENDPOINT_WAIT:
                /* 已定义但尚未实现：需要 C-02/C-04/IPC，绝不假装成功。 */
                ret = DONOS_E_NOSYS;
                stats.nosys_calls++;
                break;
        default:
                ret = DONOS_E_NOSYS;
                stats.nosys_calls++;
                break;
        }

        stats.last_ret = ret;
        return ret;
}
