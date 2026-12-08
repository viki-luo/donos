/* SPDX-License-Identifier: GPL-2.0-only */
#include <donos/abi_v1.h>
#include <stdio.h>
#include <string.h>
static unsigned failures;
static void check(const char *name, int ok)
{
        printf("  %s %s\n", ok ? "ok  " : "FAIL", name);
        failures += !ok;
}
int main(void)
{
        donos_motion_v1 e = { .abi_version = 1, .size_bytes = 96,
                .wire = 1, .issued_at_ns = 10, .duration_ns = 20,
                .dof = 1, .motion_q = { -4294967296LL } };
        check("valid signed motion", donos_motion_validate_v1(&e, 10) == 0);
        check("inclusive acceptance endpoint", donos_motion_validate_v1(&e, 30) == 0);
        check("expired event", donos_motion_validate_v1(&e, 31) == DONOS_E_DEADLINE);
        check("future event", donos_motion_validate_v1(&e, 9) == DONOS_E_INVAL);
        check("null trusted copy", donos_motion_validate_v1(0, 10) == DONOS_E_INVAL);
        e.abi_version = 2;
        check("wrong version", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.abi_version = 1; e.size_bytes = 95;
        check("short structure", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.size_bytes = 97;
        check("long structure", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.size_bytes = 96; e.reserved0 = 1;
        check("reserved field", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.reserved0 = 0; e.dof = 7;
        check("invalid dof", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.dof = 0;
        check("zero dof", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.dof = 1; e.motion_q[5] = 1;
        check("unused axis", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.motion_q[5] = 0; e.duration_ns = 0;
        check("empty window", donos_motion_validate_v1(&e, 10) == DONOS_E_INVAL);
        e.duration_ns = UINT64_MAX;
        check("window overflow", donos_motion_validate_v1(&e, 10) == DONOS_E_OVERFLOW);
        e.duration_ns = 20;
        donos_message_v1 msg = { .abi_version = 1, .size_bytes = 144,
                .destination = 7, .kind = DONOS_ABI_MESSAGE_MOTION };
        memcpy(msg.payload, &e, sizeof e);
        donos_motion_v1 decoded;
        memcpy(&decoded, msg.payload, sizeof decoded);
        check("complete motion payload roundtrip", memcmp(&e, &decoded, sizeof e) == 0);
        check("motion envelope", donos_message_validate_v1(&msg, 144, 7) == 0);
        msg.kind = 2;
        check("unknown kind", donos_message_validate_v1(&msg, 144, 7) == DONOS_E_INVAL);
        msg.kind = 0; msg.source = 1;
        check("forged source", donos_message_validate_v1(&msg, 144, 7) == DONOS_E_INVAL);
        msg.source = 0; msg.sequence = 1;
        check("forged sequence", donos_message_validate_v1(&msg, 144, 7) == DONOS_E_INVAL);
        msg.sequence = 0; msg.flags = 1;
        check("unknown flags", donos_message_validate_v1(&msg, 144, 7) == DONOS_E_INVAL);
        msg.flags = 0;
        check("wrong destination", donos_message_validate_v1(&msg, 144, 8) == DONOS_E_INVAL);
        check("wrong message size", donos_message_validate_v1(&msg, 143, 7) == DONOS_E_INVAL);
        check("negative-result handle forbidden", donos_message_validate_v1(&msg, 144, UINT64_MAX) == DONOS_E_INVAL);
        uint64_t deadline = 123;
        check("poll deadline", donos_wait_deadline_v1(10, 0, &deadline) == 0 && deadline == 10);
        check("maximum finite deadline", donos_wait_deadline_v1(0, UINT64_MAX, &deadline) == 0 && deadline == UINT64_MAX);
        check("wait overflow preserves output", donos_wait_deadline_v1(1, UINT64_MAX, &deadline) == DONOS_E_OVERFLOW && deadline == UINT64_MAX);
        check("null deadline", donos_wait_deadline_v1(0, 0, 0) == DONOS_E_INVAL);
        printf("ABI host failures = %u\n", failures);
        return failures ? 1 : 0;
}
