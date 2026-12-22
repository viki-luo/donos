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

/*
 * 用户栈页指针校验与内核侧地址换算。用户 VA 空间就是两个固定页
 * （code@0x400000、stack@0x401000），内核侧地址来自 arch_user_frame
 * 的恒等映射池——不需要跨页表拷贝。
 * 返回 0 表示范围非法（越页/越界）；否则返回内核侧可读写字节指针。
 */
static uint8_t *user_stack_buf(int64_t owner, uint64_t va, uint64_t size)
{
        kernel_ctx_t c = (kernel_ctx_t)owner;
        uint8_t *base;
        uint64_t lo = KERNEL_USER_STACK_VA, hi = KERNEL_USER_STACK_TOP;

        /* ABI §5：用户缓冲指针 8 字节对齐。未对齐即拒绝——当前实现是
         * 字节拷贝，不会立刻出错，但把未对齐推迟到自然对齐访问处会
         * 变成更危险的现场。 */
        if (owner == 0 || va < lo || size == 0 || size > 0x1000u ||
            va > hi - size || (va & 7u) != 0)
                return 0;
        base = arch_user_frame((unsigned)kernel_ctx_inspect(c)->priv, 1);
        return base ? base + (va - lo) : 0;
}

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
                        uint8_t *src = user_stack_buf(
                                (int64_t)kernel_ctx_current(), a2, a3);
                        uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES];
                        unsigned k;

                        if (!src || a3 != KERNEL_ENDPOINT_MSG_BYTES) {
                                ret = DONOS_E_INVAL;
                                stats.nosys_calls++;
                                break;
                        }
                        for (k = 0; k < a3; k++)
                                msg[k] = src[k];
                        ret = kernel_endpoint_send(
                                a1, (int64_t)kernel_ctx_current(), msg);
                        /* 输入缓冲保持原样：失败（含队满/权限/校验拒绝）
                         * 不清零——发送失败后用户必须还能重试原消息。
                         * ABI 只要求完整 copy-in 后校验与提交。 */
                }
                break;
        case DONOS_SYS_ENDPOINT_WAIT:
                /* endpoint=a1, output_ptr=a2, output_size=a3,
                 * timeout_ns=a4（首版轮询语义：队空 E_AGAIN，不阻塞） */
                {
                        uint8_t *dst = user_stack_buf(
                                (int64_t)kernel_ctx_current(), a2, a3);
                        uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES];
                        unsigned k;

                        if (!dst || a3 != KERNEL_ENDPOINT_MSG_BYTES) {
                                ret = DONOS_E_INVAL;
                                stats.nosys_calls++;
                                break;
                        }
                        ret = kernel_endpoint_wait(
                                a1, (int64_t)kernel_ctx_current(), msg);
                        if (ret == 0) {
                                for (k = 0; k < a3; k++)
                                        dst[k] = msg[k];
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


