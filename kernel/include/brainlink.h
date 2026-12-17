/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/brainlink.h — R3 外部大脑链路（QEMU 串口，有界帧协议）
 *
 * 大脑在 QEMU **之外**的宿主机上运行（tools/brain_link.py），经
 * 虚拟串口与本模块对话。设计铁律：
 *   - 通信绝不阻塞执行服务：轮询逐字节收，无字节立即返回；
 *   - 只有**完整且校验通过**的帧才会改变任务状态，半个包永远
 *     不可能成为已接受的任务；
 *   - 请求去重：同一 request_id 的重复提交只回执、不重复执行；
 *   - 链路断开只是"没有新字节"，已接受的任务仍由执行层推进
 *     （kernel/task.c 的自主收敛），这正是断线自主的机制基础。
 */
#ifndef DONOS_KERNEL_BRAINLINK_H
#define DONOS_KERNEL_BRAINLINK_H

#include "task.h"

#define BRAINLINK_VER       1u
/* 帧头 4 字节（ver,type,seq,len）+ 载荷 + 校验和 2 字节（和的低 16 位） */
#define BRAINLINK_HDR       4u
#define BRAINLINK_CKSUM     2u
#define BRAINLINK_MAX_PAYLOAD 32u
#define BRAINLINK_MAX_FRAME (BRAINLINK_HDR + BRAINLINK_MAX_PAYLOAD + BRAINLINK_CKSUM)
/* 半包接收 idle 上限；超时只拒绝当前残帧，不触碰已受理任务。 */
#define BRAINLINK_RX_TIMEOUT_NS 100000000ULL

/* 帧 type（大脑 → DONos） */
#define BL_REQ_TASK   0x01u   /* 载荷 32B：request_id, target, tol, rate, period_ns */
#define BL_REQ_QUERY  0x02u   /* 载荷 0B */
#define BL_REQ_CANCEL 0x03u   /* 载荷 0B */

/* 帧 type（DONos → 大脑） */
#define BL_RSP_ACCEPT 0x81u   /* 载荷 4B：request_id */
#define BL_RSP_REJECT 0x82u   /* 载荷 6B：request_id, len_seen, reason */
#define BL_RSP_STATUS 0x83u   /* 载荷 16B：request_id, done, cmd_zero, stop_requested, stop_confirmed, fault, target_reached, stop_unconfirmed, cancelled, position_m */

/* REJECT reason */
#define BL_REJ_BAD_VER   1u
#define BL_REJ_BAD_CKSUM 2u
#define BL_REJ_OVERSIZE  3u
#define BL_REJ_BAD_TYPE  4u
#define BL_REJ_BAD_LEN   5u
#define BL_REJ_BAD_PARAM 6u
#define BL_REJ_RX_TIMEOUT 7u
#define BL_REJ_BUSY      8u   /* 评审 P2-3：活动任务未完成，拒绝替换 */

typedef struct {
        wire_t       axis;           /* 本链路控制的轴（内核自持物件） */
        kernel_task_t task;          /* 单活动任务 */
        u32          last_request;   /* 最近一次受理的 request_id（去重键） */
        bool         linked;         /* 是否受理过任务（用于状态回执） */
        /* 接收状态机 */
        unsigned rx_state;           /* 0 找头, 1 收载荷 */
        u8       hdr[BRAINLINK_HDR];
        u8       payload[BRAINLINK_MAX_PAYLOAD + BRAINLINK_CKSUM];
                                     /* 校验两字节也暂存在这里，避免越界 */
        unsigned rx_got;             /* 已收帧内字节数 */
        u16      rx_sum;             /* 头+载荷累计和 */
        u64      rx_last_ns;         /* 最近一个接收字节的执行时刻 */
} kernel_brainlink_t;

/* axis 是内核自持的演示轴接线（大脑不选轴——C-04 之前只有一根）。 */
void kernel_brainlink_init(kernel_brainlink_t *b, wire_t axis);

/*
 * 从串口收全部待读字节并处理。每帧处理结果经串口回执。
 * 非阻塞：无数据立即返回。返回本次调用受理/拒绝的帧数（诊断用）。
 */
unsigned kernel_brainlink_poll(kernel_brainlink_t *b, u64 now_ns);

/* 供自检直接注入字节流（绕过串口，逐字节等价）。 */
unsigned kernel_brainlink_feed(kernel_brainlink_t *b, u64 now_ns,
                               const u8 *bytes, unsigned n);

#endif /* DONOS_KERNEL_BRAINLINK_H */