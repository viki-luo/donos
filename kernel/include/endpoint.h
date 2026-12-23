/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/endpoint.h — C-04 最小端点机制（能力与队列）
 *
 * 固定容量端点表：世代句柄（不复用）、每端点 FIFO、创建者即
 * OWN/RECEIVE/SEND（根服务授予接口与 SEND 委托属后续阶段，
 * 首版剪裁已在 CHANGELOG 声明）。消息为 donos_message_v1
 * （144 字节），头校验走 include/donos/abi_v1.h 的现成校验器。
 *
 * 边界（首版）：端点 4 个槽，每端点 FIFO 深度 16、容量 1..16；
 * 消息 144 字节；总静态 FIFO = 4 × 16 × 144 = 9216 字节（含
 * 每槽元数据，约 9.4 KB），不足以支撑 64 条队列。ABI 尚未发布，
 * 能力范围以此为准。
 *
 * 不含并发原语（单核协作模型，check-single-core 扫描约束）。
 */
#ifndef DONOS_KERNEL_ENDPOINT_H
#define DONOS_KERNEL_ENDPOINT_H

#include "../../include/donos/abi_v1.h"
#include <stdint.h>

#define KERNEL_ENDPOINT_MAX       4u
#define KERNEL_ENDPOINT_QUEUE_MAX 16u   /* per-endpoint queue depth */
#define KERNEL_ENDPOINT_MSG_BYTES 144u   /* sizeof(donos_message_v1) */

/* 内核实现与公共 ABI 头（DONOS_ABI_QUEUE_MAX）必须一致——防止再次分叉。 */
_Static_assert(KERNEL_ENDPOINT_QUEUE_MAX == DONOS_ABI_QUEUE_MAX,
               "endpoint queue depth must match the public ABI");

void kernel_endpoint_init(void);
#if DONOS_SELFTEST
void kernel_endpoint_reset_for_test(void);
#endif

/* create: capacity 1..16, flags 必须为 0；成功返回世代句柄（>0）。
 * owner 为创建者上下文句柄（权限主体）。 */
int64_t kernel_endpoint_create(uint64_t capacity, uint64_t flags,
                               int64_t owner);

/* send: 校验入口参数（句柄存在、权限、144 字节头），
 * 队满返回 E_AGAIN（不覆盖、不分配序号）。成功时内核回填
 * source=sender、sequence=每端点从 1 递增，然后入队。 */
int64_t kernel_endpoint_send(uint64_t endpoint, int64_t sender,
                             const uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES]);

/* wait: 队列有消息则出队一条复制到 out 并返回 0；timeout==0
 * 且队空返回 E_AGAIN。带 timeout 的阻塞 park 由 syscall/context 层完成，
 * 本层只提供单次 peek/consume 原语。句柄无效返回 E_INVAL。 */
int64_t kernel_endpoint_wait(uint64_t endpoint, int64_t receiver,
                             uint8_t out[KERNEL_ENDPOINT_MSG_BYTES]);
int64_t kernel_endpoint_ready(uint64_t endpoint, int64_t receiver);
int64_t kernel_endpoint_peek(uint64_t endpoint, int64_t receiver,
                             uint8_t out[KERNEL_ENDPOINT_MSG_BYTES]);
int64_t kernel_endpoint_consume(uint64_t endpoint, int64_t receiver);

#endif /* DONOS_KERNEL_ENDPOINT_H */
