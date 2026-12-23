/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/endpoint.c — C-04 最小端点机制
 *
 * 语义（与 docs/syscall-abi.md 对齐）：
 *   - 句柄 = (世代 << 8) | (索引 + 1)，世代从 1 递增，永不复用；
 *     世代耗尽（UINT8_MAX）则该槽退休。句柄 > 0，编码 <= INT64_MAX。
 *   - capacity 1..16；flags 必须为 0（首版未定义任何标志位）。
 *   - 消息 donos_message_v1（144 字节）：abi_version==1、
 *     size_bytes==144、source==0、sequence==0、flags==0、
 *     destination==endpoint、kind<=1 由 donos_message_validate_v1
 *     校验；入队成功时内核回填 source=sender、sequence=每端点递增。
 *   - 队满 E_AGAIN；不覆盖、不分配序号。
 *   - 权限首版：创建者持有 OWN/RECEIVE/SEND（根服务授予接口与
 *     委托属后续阶段，CHANGELOG 已声明）。
 *
 * 不含并发原语：单核协作模型，所有调用都发生在引导上下文的
 * 系统调用派发路径上。
 */
#include "endpoint.h"

#include <stddef.h>
#include <stdbool.h>

typedef struct {
        bool     used;
        uint64_t gen;      /* 世代，从 1 */
        int64_t  owner;    /* 创建者上下文句柄 */
        uint64_t capacity;
        uint64_t head;     /* 下一条出队消息 */
        uint64_t count;    /* 队列中的消息数 */
        uint64_t seq;      /* 已分配的最大序号（从 0，入队时 ++） */
        uint8_t  msgs[KERNEL_ENDPOINT_QUEUE_MAX][KERNEL_ENDPOINT_MSG_BYTES];
} endpoint_slot_t;

static endpoint_slot_t table[KERNEL_ENDPOINT_MAX];
static bool endpoint_initialized;
static unsigned scan_cur;

void kernel_endpoint_init(void)
{
        /* 启动阶段显式调用一次。重复调用不破坏活动端点、队列或世代；
         * 这避免 warm reset/测试重入把仍被引用的句柄静默复活。 */
        if (endpoint_initialized)
                return;
        for (unsigned i = 0; i < KERNEL_ENDPOINT_MAX; i++) {
                table[i].used = false;
                table[i].gen = 0;
                table[i].owner = 0;
                table[i].capacity = 0;
                table[i].head = 0;
                table[i].count = 0;
                table[i].seq = 0;
        }
        scan_cur = 0;
        endpoint_initialized = true;
}

#if DONOS_SELFTEST
void kernel_endpoint_reset_for_test(void)
{
        endpoint_initialized = false;
        kernel_endpoint_init();
}
#endif

/*
 * 句柄解析：三种结局各自返回明确的错误码（ABI §6）：
 *   EP_OK          → 槽位与世代一致；
 *   EP_INVAL       → 句柄格式非法（0 / 超过 INT64_MAX / 槽索引越界 /
 *                    世代为 0）；
 *   EP_DEAD        → 槽位存在但世代不匹配（旧世代句柄 / 已退休槽）。
 * idx 仅在 EP_OK 时有效；0 不是合法槽索引。
 */
typedef enum {
        EP_OK = 0,
        EP_INVAL,
        EP_DEAD,
} endpoint_handle_result_t;

static endpoint_handle_result_t handle_lookup(uint64_t endpoint,
                                              int64_t *ret)
{
        uint64_t gen = endpoint >> 8;
        uint64_t idx = endpoint & 0xFFu;

        if (endpoint == 0 || endpoint > (uint64_t)INT64_MAX || gen == 0 ||
            idx == 0 || idx > KERNEL_ENDPOINT_MAX) {
                *ret = DONOS_E_INVAL;
                return EP_INVAL;
        }
        {
                endpoint_slot_t *e = &table[idx - 1];

                if (!e->used || e->gen != gen) {
                        *ret = DONOS_E_DEAD;
                        return EP_DEAD;
                }
        }
        return EP_OK;
}


/* scan_hint：create 的扫描起点（轮转而非总是 0，减少表头聚集） */
static unsigned scan_hint(void)
{
        scan_cur = (scan_cur + 1) % KERNEL_ENDPOINT_MAX;
        return scan_cur;
}

int64_t kernel_endpoint_create(uint64_t capacity, uint64_t flags,
                               int64_t owner)
{
        endpoint_slot_t *e = 0;
        unsigned i, slot = 0;
        uint64_t gen;

        if (capacity == 0 || capacity > KERNEL_ENDPOINT_QUEUE_MAX ||
            flags != 0 || owner == 0)
                return DONOS_E_INVAL;

        for (i = 0; i < KERNEL_ENDPOINT_MAX; i++) {
                unsigned probe = (unsigned)((scan_hint() + i) %
                                            KERNEL_ENDPOINT_MAX);

                if (!table[probe].used) {
                        slot = probe + 1;
                        e = &table[probe];
                        break;
                }
        }
        if (!e)
                return DONOS_E_LIMIT;   /* 端点表满 */

        gen = e->gen + 1;
        if (gen > 0xFFu) {
                /* 世代耗尽：该槽退休，永不复用（ABI「世代耗尽退休」）。 */
                e->used = false;
                return DONOS_E_LIMIT;
        }

        e->used = true;
        e->gen = gen;
        e->owner = owner;
        e->capacity = capacity;
        e->head = 0;
        e->count = 0;
        e->seq = 0;
        return (int64_t)((gen << 8) | (uint64_t)slot);
}

int64_t kernel_endpoint_send(uint64_t endpoint, int64_t sender,
                             const uint8_t msg[KERNEL_ENDPOINT_MSG_BYTES])
{
        endpoint_slot_t *e;
        unsigned idx;
        uint64_t tail, seq;
        donos_message_v1 m;
        int64_t herr;

        switch (handle_lookup(endpoint, &herr)) {
        case EP_OK:
                break;
        case EP_INVAL:
        case EP_DEAD:
                return herr;    /* 格式非法 E_INVAL / 死世代 E_DEAD */
        }
        idx = (unsigned)(endpoint & 0xFFu);
        e = &table[idx - 1];

        if (e->owner != sender)
                return DONOS_E_PERMISSION;   /* 首版：仅创建者 */

        /* 先完整拷贝进可信内存，再做校验（ABI：纯校验在完整拷贝之后）。 */
        {
                unsigned k;

                for (k = 0; k < KERNEL_ENDPOINT_MSG_BYTES; k++)
                        ((uint8_t *)&m)[k] = msg[k];
        }
        {
                int v = donos_message_validate_v1(&m, KERNEL_ENDPOINT_MSG_BYTES,
                                                  endpoint);

                if (v != 0)
                        return v;
        }

        if (e->count >= e->capacity)
                return DONOS_E_AGAIN;   /* 队满：不覆盖、不分配序号 */

        seq = e->seq + 1;
        if (seq == 0)
                return DONOS_E_OVERFLOW;   /* 序号溢出：拒绝，不推进 */

        tail = (e->head + e->count) % e->capacity;
        {
                unsigned k;

        /* ABI：入队成功时内核回填可信 source 和队列序号（消息体内）。 */
        m.sequence = seq;
        m.source = sender;

                for (k = 0; k < KERNEL_ENDPOINT_MSG_BYTES; k++)
                        e->msgs[tail][k] = ((const uint8_t *)&m)[k];
        }
        e->seq = seq;
        e->count++;
        return 0;
}

int64_t kernel_endpoint_ready(uint64_t endpoint, int64_t receiver)
{
        int64_t herr;
        unsigned idx;
        endpoint_slot_t *e;

        switch (handle_lookup(endpoint, &herr)) {
        case EP_OK: break;
        case EP_INVAL:
        case EP_DEAD: return herr;
        }
        idx = (unsigned)(endpoint & 0xFFu);
        e = &table[idx - 1];
        if (e->owner != receiver)
                return DONOS_E_PERMISSION;
        return e->count ? 1 : 0;
}

int64_t kernel_endpoint_peek(uint64_t endpoint, int64_t receiver,
                             uint8_t out[KERNEL_ENDPOINT_MSG_BYTES])
{
        int64_t herr;
        unsigned idx, k;
        endpoint_slot_t *e;

        switch (handle_lookup(endpoint, &herr)) {
        case EP_OK: break;
        case EP_INVAL:
        case EP_DEAD: return herr;
        }
        idx = (unsigned)(endpoint & 0xFFu);
        e = &table[idx - 1];
        if (e->owner != receiver)
                return DONOS_E_PERMISSION;
        if (!e->count)
                return DONOS_E_AGAIN;
        for (k = 0; k < KERNEL_ENDPOINT_MSG_BYTES; k++)
                out[k] = e->msgs[e->head][k];
        return 0;
}

int64_t kernel_endpoint_consume(uint64_t endpoint, int64_t receiver)
{
        int64_t herr;
        unsigned idx;
        endpoint_slot_t *e;

        switch (handle_lookup(endpoint, &herr)) {
        case EP_OK: break;
        case EP_INVAL:
        case EP_DEAD: return herr;
        }
        idx = (unsigned)(endpoint & 0xFFu);
        e = &table[idx - 1];
        if (e->owner != receiver)
                return DONOS_E_PERMISSION;
        if (!e->count)
                return DONOS_E_AGAIN;
        e->head = (e->head + 1) % e->capacity;
        e->count--;
        return 0;
}

int64_t kernel_endpoint_wait(uint64_t endpoint, int64_t receiver,
                             uint8_t out[KERNEL_ENDPOINT_MSG_BYTES])
{
        endpoint_slot_t *e;
        unsigned idx;
        uint64_t head;
        unsigned k;
        int64_t herr;

        switch (handle_lookup(endpoint, &herr)) {
        case EP_OK:
                break;
        case EP_INVAL:
        case EP_DEAD:
                return herr;
        }
        idx = (unsigned)(endpoint & 0xFFu);
        e = &table[idx - 1];

        if (e->owner != receiver)
                return DONOS_E_PERMISSION;

        if (e->count == 0)
                return DONOS_E_AGAIN;   /* 队空：轮询语义（本版不睡眠） */

        head = e->head;
        for (k = 0; k < KERNEL_ENDPOINT_MSG_BYTES; k++)
                out[k] = e->msgs[head][k];
        e->head = (head + 1) % e->capacity;
        e->count--;
        return 0;
}



