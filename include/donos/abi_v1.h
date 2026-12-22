/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DONOS_ABI_V1_H
#define DONOS_ABI_V1_H
/* Wire layouts only: no dependency on the motion base or kernel internals.
 * v1 targets little-endian 64-bit machines. All structures align to 8 bytes.
 * These declarations do not implement syscall dispatch or memory protection. */
#include <stdint.h>
#include <stddef.h>

#define DONOS_ABI_VERSION 1u
#define DONOS_ABI_HANDLE_MAX INT64_MAX
/* C-04 首版静态端点队列深度上限：4 个端点槽 × 每端点 16 条。ABI 未发布，
 * 修正草案与实现/文档对齐（原草案 64 从未实现过）。 */
#define DONOS_ABI_QUEUE_MAX 16u
#define DONOS_ABI_MESSAGE_OPAQUE 0u
#define DONOS_ABI_MESSAGE_MOTION 1u
#define DONOS_ABI_SAMPLE_VALID 1u
#define DONOS_ABI_DEVICE_ATTACHED 2u
#define DONOS_ABI_READ 1u
#define DONOS_ABI_APPLY 2u
#define DONOS_ABI_ATTACH 4u
#define DONOS_ABI_DELEGATE 8u
#define DONOS_ABI_SAMPLE_UNTRIED 0u
#define DONOS_ABI_SAMPLE_OK 1u
#define DONOS_ABI_SAMPLE_FAILED 2u
#define DONOS_ABI_SAMPLE_NO_CALLBACK 3u

#define DONOS_SYS_MOTION_APPLY 1u
#define DONOS_SYS_OBJECT_READ 2u
#define DONOS_SYS_ENDPOINT_CREATE 3u
#define DONOS_SYS_ENDPOINT_SEND 4u
#define DONOS_SYS_ENDPOINT_WAIT 5u
#define DONOS_SYS_YIELD 6u
#define DONOS_SYS_EXIT 7u
#define DONOS_SYS_TIME_READ 8u

#define DONOS_E_INVAL (-1)
#define DONOS_E_NO_WIRE (-2)
#define DONOS_E_NO_FRAME (-3)
#define DONOS_E_PERMISSION (-4)
#define DONOS_E_AGAIN (-5)
#define DONOS_E_TIMEOUT (-6)
#define DONOS_E_OVERFLOW (-7)
#define DONOS_E_DEAD (-8)
#define DONOS_E_NOSYS (-9)
#define DONOS_E_LIMIT (-10)
#define DONOS_E_DEADLINE (-11)

typedef struct {
        uint32_t abi_version;
        uint32_t size_bytes;
        uint64_t wire;
        uint64_t frame;
        uint64_t issued_at_ns;
        uint64_t duration_ns;
        uint32_t dof;
        uint32_t reserved0;
        int64_t motion_q[6];
} donos_motion_v1;

typedef struct {
        uint32_t abi_version;
        uint32_t size_bytes;
        int64_t position_q[3];
        int64_t orientation_q[4];
        int64_t linear_q[3];
        int64_t angular_q[3];
        uint64_t sample_success_at_ns;
        uint64_t observed_at_ns;
        uint32_t sample_status;
        uint32_t flags;
} donos_object_v1;

typedef struct {
        uint32_t abi_version;
        uint32_t size_bytes;
        uint64_t sequence;
        uint64_t source;
        uint64_t destination;
        uint64_t issued_at_ns;
        uint32_t kind;
        uint32_t flags;
        uint64_t payload[12];
} donos_message_v1;

#define DONOS_OFFSET(type, member, value) \
        _Static_assert(offsetof(type, member) == (value), #type "." #member)
#define DONOS_LAYOUT(type, bytes) \
        _Static_assert(sizeof(type) == (bytes), #type " size"); \
        _Static_assert(_Alignof(type) == 8, #type " alignment")
DONOS_LAYOUT(donos_motion_v1, 96);
DONOS_OFFSET(donos_motion_v1, abi_version, 0);
DONOS_OFFSET(donos_motion_v1, size_bytes, 4);
DONOS_OFFSET(donos_motion_v1, wire, 8);
DONOS_OFFSET(donos_motion_v1, frame, 16);
DONOS_OFFSET(donos_motion_v1, issued_at_ns, 24);
DONOS_OFFSET(donos_motion_v1, duration_ns, 32);
DONOS_OFFSET(donos_motion_v1, dof, 40);
DONOS_OFFSET(donos_motion_v1, reserved0, 44);
DONOS_OFFSET(donos_motion_v1, motion_q, 48);
DONOS_LAYOUT(donos_object_v1, 136);
DONOS_OFFSET(donos_object_v1, abi_version, 0);
DONOS_OFFSET(donos_object_v1, size_bytes, 4);
DONOS_OFFSET(donos_object_v1, position_q, 8);
DONOS_OFFSET(donos_object_v1, orientation_q, 32);
DONOS_OFFSET(donos_object_v1, linear_q, 64);
DONOS_OFFSET(donos_object_v1, angular_q, 88);
DONOS_OFFSET(donos_object_v1, sample_success_at_ns, 112);
DONOS_OFFSET(donos_object_v1, observed_at_ns, 120);
DONOS_OFFSET(donos_object_v1, sample_status, 128);
DONOS_OFFSET(donos_object_v1, flags, 132);
DONOS_LAYOUT(donos_message_v1, 144);
DONOS_OFFSET(donos_message_v1, abi_version, 0);
DONOS_OFFSET(donos_message_v1, size_bytes, 4);
DONOS_OFFSET(donos_message_v1, sequence, 8);
DONOS_OFFSET(donos_message_v1, source, 16);
DONOS_OFFSET(donos_message_v1, destination, 24);
DONOS_OFFSET(donos_message_v1, issued_at_ns, 32);
DONOS_OFFSET(donos_message_v1, kind, 40);
DONOS_OFFSET(donos_message_v1, flags, 44);
DONOS_OFFSET(donos_message_v1, payload, 48);
_Static_assert(sizeof(((donos_message_v1 *)0)->payload) >= sizeof(donos_motion_v1),
               "IPC must fit a complete motion event");
#undef DONOS_LAYOUT
#undef DONOS_OFFSET

/* Pure validation AFTER a complete copy into trusted memory. A non-null
 * pointer is not proof of user accessibility; kernel copyin must establish it.
 * No liveness, authorization, device bounds or driver checks occur here. */
static inline int donos_motion_validate_v1(const donos_motion_v1 *event,
                                          uint64_t now_ns)
{
        if (!event || event->abi_version != DONOS_ABI_VERSION ||
            event->size_bytes != sizeof(*event) || event->reserved0 ||
            !event->wire || event->dof == 0 || event->dof > 6 ||
            !event->duration_ns || event->issued_at_ns > now_ns)
                return DONOS_E_INVAL;
        for (uint32_t i = event->dof; i < 6; i++)
                if (event->motion_q[i])
                        return DONOS_E_INVAL;
        if (event->issued_at_ns > UINT64_MAX - event->duration_ns)
                return DONOS_E_OVERFLOW;
        if (now_ns > event->issued_at_ns + event->duration_ns)
                return DONOS_E_DEADLINE;
        return 0;
}

/* Send-side header: kernel assigns source/sequence after successful enqueue.
 * Motion payload validation is a separate receiver/service operation. */
static inline int donos_message_validate_v1(const donos_message_v1 *msg,
                                           uint64_t size, uint64_t endpoint)
{
        if (!msg || size != sizeof(*msg) ||
            msg->abi_version != DONOS_ABI_VERSION || msg->size_bytes != sizeof(*msg) ||
            msg->source || msg->sequence || msg->flags ||
            !endpoint || endpoint > DONOS_ABI_HANDLE_MAX ||
            msg->destination != endpoint || msg->kind > DONOS_ABI_MESSAGE_MOTION)
                return DONOS_E_INVAL;
        return 0;
}

/* v1 has finite relative waits only; zero is a poll. */
static inline int donos_wait_deadline_v1(uint64_t now_ns, uint64_t timeout_ns,
                                         uint64_t *deadline)
{
        if (!deadline)
                return DONOS_E_INVAL;
        if (now_ns > UINT64_MAX - timeout_ns)
                return DONOS_E_OVERFLOW;
        *deadline = now_ns + timeout_ns;
        return 0;
}
#endif
