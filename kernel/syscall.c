/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/syscall.c — 系统调用派发（C-01 最小实现）
 *
 * C-01 只打通「无物理副作用」的路径：
 *   - sys_time_read（8）：返回执行层单调时钟（已有 object_now_ns）。
 *   - sys_yield（6）：C-01 为协作式，无其他可运行上下文时直接返回 0。
 *   endpoint_*（C-04 首版）：端点表 + 世代句柄 + FIFO，用户指针
 *   经 arch_user_frame 池别名校验换算；motion_apply/object_read
 *   仍返回 E_NOSYS（需要设备能力检查，后续阶段）。
 *
 * 契约（executor-contract §5 C-01）：退出路径不触碰物件表。
 */
#include "syscall.h"
#include "endpoint.h"
#include "user.h"
#include "user_copy.h"
#include "context.h"
#include "time.h"

static kernel_syscall_stats_t stats;

const kernel_syscall_stats_t *kernel_syscall_stats(void)
{
        return &stats;
}

/*
 * kernel_now_ns() 来自架构单调时钟：x86 是 PIT tick，riscv 是 time CSR。
 * 它不依赖 object_run()，因此适合 syscall 与未来 endpoint timeout。
 */

/* User pointers are handled by kernel/user_copy.c; syscall code never
 * aliases the user-page pool directly. */

static int64_t sys_time_read(void)
{
        uint64_t now = kernel_now_ns();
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
        case DONOS_SYS_ENDPOINT_CREATE:
                /* capacity=a1, flags=a2；创建者=当前上下文 */
                ret = kernel_endpoint_create(
                        a1, a2, (int64_t)kernel_ctx_current());
                break;
        case DONOS_SYS_ENDPOINT_SEND:
                /* endpoint=a1, input_ptr=a2, input_size=a3 */
                {
                        uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES];
                        kernel_ctx_t ctx = kernel_ctx_current();

                        if (a3 != KERNEL_ENDPOINT_MSG_BYTES ||
                            !kernel_copyin(ctx, msg, a2, a3)) {
                                ret = DONOS_E_INVAL;
                                stats.nosys_calls++;
                                break;
                        }
                        ret = kernel_endpoint_send(a1, (int64_t)ctx, msg);
                        if (ret == 0)
                                kernel_ctx_wake_endpoint(a1);
                        /* kernel_copyin is transactional from the user's view:
                         * the input buffer is never modified, including refusal. */
                }
                break;
        case DONOS_SYS_ENDPOINT_WAIT:
                /* endpoint=a1, output_ptr=a2, output_size=a3,
                 * timeout_ns=a4（首版轮询语义：队空 E_AGAIN，不阻塞） */
                {
                        uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES];
                        kernel_ctx_t ctx = kernel_ctx_current();

                        if (a3 != KERNEL_ENDPOINT_MSG_BYTES ||
                            !kernel_user_range_check(ctx, a2, a3,
                                                     KERNEL_USER_ACCESS_WRITE)) {
                                ret = DONOS_E_INVAL;
                                stats.nosys_calls++;
                                break;
                        }
                        ret = kernel_endpoint_wait(a1, (int64_t)ctx, msg);
                        if (ret == 0 && !kernel_copyout(ctx, a2, msg, a3))
                                ret = DONOS_E_INVAL;
                        if (ret == DONOS_E_AGAIN && a4 != 0) {
                                uint64_t now = kernel_now_ns();
                                uint64_t deadline;
                                int64_t ready;

                                if (now > UINT64_MAX - a4) {
                                        ret = DONOS_E_OVERFLOW;
                                        break;
                                }
                                deadline = now + a4;
                                ready = kernel_endpoint_ready(a1, (int64_t)ctx);
                                if (ready != 0) {
                                        ret = ready < 0 ? ready : DONOS_E_AGAIN;
                                        break;
                                }
                                if (!kernel_ctx_wait_prepare(a1, a2, a3,
                                                             deadline)) {
                                        ret = DONOS_E_INVAL;
                                        break;
                                }
                                ret = DONOS_E_BLOCKED;
                        }
                }
                break;
        case DONOS_SYS_MOTION_APPLY:
        case DONOS_SYS_OBJECT_READ:
                /* 已定义但尚未实现：需要设备能力检查，绝不假装成功。 */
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
