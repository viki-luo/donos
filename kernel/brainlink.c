/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/brainlink.c — R3 外部大脑链路实现
 *
 * 帧格式（小端，见 brainlink.h）：
 *   [0] ver=1  [1] type  [2] seq（回执原样带回）  [3] payload_len
 *   [4..4+len) payload
 *   [..+2)     checksum：帧头+载荷逐字节和的低 16 位
 *
 * 回执经串口以十六进制转义行发出（每字节两个 hex 字符 + '\n'），
 * 与文本控制台共享通道且互不混淆（hex 行只含 [0-9a-f]）。
 *
 * 去重：BL_REQ_TASK 携带 request_id；与 last_request 相同的重复
 * 提交只回 ACCEPT、不重启任务——回执丢失后大脑重发不会让电机
 * 把已完成的行程再走一遍。
 */
#include "brainlink.h"

#include "arch.h"

#include <stddef.h>

/* 架构层提供的非阻塞串口读 */
extern int  arch_trychar(void);

static u32 ld32(const u8 *p)
{
        return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
               ((u32)p[3] << 24);
}

static u64 ld64(const u8 *p)
{
        return (u64)ld32(p) | ((u64)ld32(p + 4) << 32);
}

static void st32(u8 *p, u32 v)
{
        p[0] = (u8)v; p[1] = (u8)(v >> 8);
        p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

void kernel_brainlink_init(kernel_brainlink_t *b, wire_t axis)
{
        kernel_task_init(&b->task);
        b->axis = axis;
        b->last_request = 0;
        b->linked = false;
        b->rx_state = 0;
        b->rx_got = 0;
        b->rx_sum = 0;
        b->rx_last_ns = 0;
}

static void reply(kernel_brainlink_t *b, u8 type, u8 seq,
                  const u8 *payload, unsigned len)
{
        static const char hexdig[] = "0123456789abcdef";
        u8 frame[BRAINLINK_HDR + BRAINLINK_MAX_PAYLOAD + BRAINLINK_CKSUM];
        char line[BRAINLINK_MAX_FRAME * 2 + 2];
        unsigned n = BRAINLINK_HDR + len + BRAINLINK_CKSUM;
        unsigned i, k = 0;
        u16 sum = 0;

        (void)b;
        frame[0] = BRAINLINK_VER;
        frame[1] = type;
        frame[2] = seq;
        frame[3] = (u8)len;
        for (i = 0; i < len; i++)
                frame[BRAINLINK_HDR + i] = payload[i];
        for (i = 0; i < BRAINLINK_HDR + len; i++)
                sum = (u16)(sum + frame[i]);
        frame[BRAINLINK_HDR + len] = (u8)(sum & 0xFFu);
        frame[BRAINLINK_HDR + len + 1] = (u8)(sum >> 8);

        for (i = 0; i < n; i++) {
                line[k++] = hexdig[frame[i] >> 4];
                line[k++] = hexdig[frame[i] & 0xFu];
        }
        line[k++] = '\n';
        line[k] = '\0';
        arch_puts(line);
}

static void reject(kernel_brainlink_t *b, u8 seq, u32 request,
                   unsigned len_seen, u8 reason)
{
        u8 out[6];

        st32(out, request);
        out[4] = (u8)len_seen;
        out[5] = reason;
        reply(b, BL_RSP_REJECT, seq, out, 6);
}

static unsigned handle_frame(kernel_brainlink_t *b, u64 now_ns,
                             const u8 *hdr, const u8 *payload)
{
        u8 type = hdr[1];
        u8 seq = hdr[2];
        u8 len = hdr[3];
        u8 out[BRAINLINK_MAX_PAYLOAD];

        if (type == BL_REQ_TASK) {
                u32 request = len >= 4 ? ld32(payload) : 0;

                if (len != 32) {
                        reject(b, seq, request, len, BL_REJ_BAD_LEN);
                        return 1;
                }
                if (request == b->last_request && b->linked) {
                        /*
                         * 去重：同一请求只回执，不重启任务。
                         * 「重发不能让电机重复执行」就落在这四行。
                         */
                        st32(out, request);
                        reply(b, BL_RSP_ACCEPT, seq, out, 4);
                        return 1;
                }
                /*
                 * 评审 P2-3：忙碌拒绝。活动任务未完成时，新 request_id
                 * 被拒且活动任务原样保留；替换必须先 CANCEL（或等完成）。
                 */
                if (kernel_task_active(&b->task)) {
                        reject(b, seq, request, len, BL_REJ_BUSY);
                        return 1;
                }
                if (!kernel_task_start(&b->task, b->axis,
                                       ld32(payload + 28),
                                       (motion_fixed_t)ld64(payload + 4),
                                       (motion_fixed_t)ld64(payload + 12),
                                       (motion_fixed_t)ld64(payload + 20))) {
                        reject(b, seq, request, len, BL_REJ_BAD_PARAM);
                        return 1;
                }
                b->last_request = request;
                b->linked = true;
                st32(out, request);
                reply(b, BL_RSP_ACCEPT, seq, out, 4);
                return 1;
        }

        if (type == BL_REQ_CANCEL) {
                u8 out[4];

                /*
                 * 评审 P2-3：取消幂等——无论是否有活动任务都回 ACCEPT，
                 * 真实状态由 STATUS 的 cancelled/done 位反映。
                 */
                st32(out, b->last_request);
                (void)kernel_task_cancel(&b->task, now_ns);
                reply(b, BL_RSP_ACCEPT, seq, out, 4);
                return 1;
        }

        if (type == BL_REQ_QUERY) {
                object_state_t st;

                /* 评审 P1/P2-3：STATUS 携带完整停止/故障/取消状态。 */
                st32(out, b->last_request);
                out[4] = (u8)(kernel_task_done(&b->task) ? 1 : 0);
                out[5] = (u8)(object_commanded_is_zero(b->task.wire) ? 1 : 0);
                out[6] = (u8)(kernel_task_stop_requested(&b->task) ? 1 : 0);
                out[7] = (u8)(kernel_task_stop_confirmed(&b->task) ? 1 : 0);
                out[8] = (u8)kernel_task_fault(&b->task);
                out[9] = (u8)(kernel_task_target_reached(&b->task) ? 1 : 0);
                out[10] = (u8)(kernel_task_stop_unconfirmed(&b->task) ? 1 : 0);
                out[11] = (u8)(kernel_task_cancelled(&b->task) ? 1 : 0);
                if (object_state(b->task.wire, &st))
                        st32(out + 12, (u32)(st.position[0] >> 32));
                else
                        st32(out + 12, 0);
                reply(b, BL_RSP_STATUS, seq, out, 16);
                return 1;
        }

        reject(b, seq, 0, len, BL_REJ_BAD_TYPE);
        return 1;
}

static unsigned expire_rx(kernel_brainlink_t *b, u64 now_ns)
{
        u8 seq = 0;

        if (b->rx_last_ns == 0 ||
            (b->rx_state == 0 && b->rx_got == 0) ||
            now_ns < b->rx_last_ns ||
            now_ns - b->rx_last_ns <= BRAINLINK_RX_TIMEOUT_NS)
                return 0;

        if (b->rx_got >= 3 || b->rx_state != 0)
                seq = b->hdr[2];
        reject(b, seq, 0, b->hdr[3], BL_REJ_RX_TIMEOUT);
        b->rx_state = 0;
        b->rx_got = 0;
        b->rx_sum = 0;
        b->rx_last_ns = 0;
        return 1;
}

unsigned kernel_brainlink_feed(kernel_brainlink_t *b, u64 now_ns,
                               const u8 *bytes, unsigned n)
{
        unsigned acted = expire_rx(b, now_ns);

        for (unsigned i = 0; i < n; i++) {
                u8 c = bytes[i];

                b->rx_last_ns = now_ns;

                if (b->rx_state == 0) {
                        if (b->rx_got == 0) {
                                if (c != BRAINLINK_VER)
                                        continue;       /* 找头：非版本字节丢弃 */
                                b->rx_sum = 0;         /* 每个新帧重新累计 */
                        }
                        b->hdr[b->rx_got++] = c;
                        b->rx_sum = (u16)(b->rx_sum + c);
                        if (b->rx_got < BRAINLINK_HDR)
                                continue;
                        if (b->hdr[3] > BRAINLINK_MAX_PAYLOAD) {
                                /* 超长帧立即拒绝并复位，不占缓冲 */
                                reject(b, b->hdr[2], 0, b->hdr[3],
                                       BL_REJ_OVERSIZE);
                                b->rx_got = 0;
                                b->rx_last_ns = 0;
                                acted++;
                                continue;
                        }
                        b->rx_state = 1;
                        b->rx_got = 0;
                        continue;
                }

                /* 状态 1：收载荷与校验 */
                if (b->rx_got < b->hdr[3]) {
                        b->payload[b->rx_got++] = c;
                        b->rx_sum = (u16)(b->rx_sum + c);
                        continue;
                }
                if (b->rx_got == b->hdr[3]) {
                        b->payload[b->rx_got++] = c;   /* 校验低字节 */
                        continue;
                }
                {
                        u16 want = (u16)(b->payload[b->hdr[3]] |
                                         ((u16)c << 8));
                        bool ok = want == b->rx_sum;

                        b->rx_state = 0;
                        b->rx_got = 0;
                        b->rx_last_ns = 0;
                        if (!ok) {
                                reject(b, b->hdr[2],
                                       b->hdr[3] >= 4 ? ld32(b->payload) : 0,
                                       b->hdr[3], BL_REJ_BAD_CKSUM);
                                acted++;
                                continue;
                        }
                        acted += handle_frame(b, now_ns, b->hdr, b->payload);
                }
        }
        return acted;
}

unsigned kernel_brainlink_poll(kernel_brainlink_t *b, u64 now_ns)
{
        u8 buf[16];
        unsigned n = 0;
        unsigned acted = expire_rx(b, now_ns);

        while (n < sizeof buf) {
                int c = arch_trychar();

                if (c < 0)
                        break;
                buf[n++] = (u8)c;
        }
        if (n)
                return acted + kernel_brainlink_feed(b, now_ns, buf, n);
        return acted;
}