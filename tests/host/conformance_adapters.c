/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * conformance_adapters.c — MO-1 clauses against the real wheel and joint adapters
 *
 * conformance_mo.c proves the standard with synthetic devices. This file proves
 * the shipped adapters honour the same clauses, using the same fault-injection
 * shape: over-limit refusal, independent measurement, honest failure, hot-swap.
 * The fake hardware is only a counter; every conversion goes through the real
 * adapter code.
 */
#include "../../base/base.c"
#include "../../base/fixed.c"
#include "../../base/quat.c"
#include "../../base/object.c"
#include "../../drivers/motion/wheel_adapter.c"
#include "../../drivers/motion/joint_adapter.c"
#include "../../drivers/motion/mo_standard.c"
#include "../../drivers/include/wheel_adapter.h"
#include "../../drivers/include/joint_adapter.h"
#include "../../drivers/include/mo_standard.h"

#include <stdint.h>
#include <stdio.h>

#define Q(v) ((motion_fixed_t)((v) * 4294967296.0))

static unsigned failures;
static const char *dut;

static void check(mo_clause_t clause, const char *what, int ok)
{
        printf("  %s [%s] %s\n", ok ? "ok  " : "FAIL",
               mo_clause_name(clause), what);
        if (!ok)
                failures++;
}

/* ---- fake wheel motor/encoder: counts in, counts out ---- */
typedef struct {
        motion_fixed_t counts_per_s;
        motion_fixed_t encoder;
        motion_fixed_t per_tick;
        bool           fail;
} fake_motor_t;

static bool fake_set(void *ctx, motion_fixed_t counts_per_s)
{
        fake_motor_t *m = ctx;
        m->counts_per_s = counts_per_s;
        return true;
}

static bool fake_enc(void *ctx, motion_fixed_t *counts)
{
        fake_motor_t *m = ctx;
        if (m->fail)
                return false;
        m->encoder += m->per_tick;
        *counts = m->encoder;
        return true;
}

static void step(u64 ns)
{
        u32 stepped = 0;

        object_run(object_now_ns() + ns, &stepped);
}

/* S-1, S-2, S-3, S-4, S-7, S-8 against the shipped wheel adapter. */
static void run_wheel(void)
{
        dut = "wheel_adapter";
        base_init();
        object_init();

        wire_t w = object_plug(1, 1000000);
        printf("\n--- device under test: %s ---\n", dut);

        wheel_params_t p = {
                .radius = Q(0.1),
                .gear_ratio = Q(2),
                .counts_per_rev = Q(1000),
                .invert = false,
        };
        fake_motor_t motor = {
                .counts_per_s = 0,
                .encoder = 0,
                .per_tick = Q(1.5),
                .fail = false,
        };
        wheel_adapter_t wa = {
                .params = p,
                .motor_set_counts = fake_set,
                .encoder_read = fake_enc,
                .ctx = &motor,
                .last_counts = 0,
                .origin_counts = 0,
                .last_sample_ns = 0,
                .primed = false,
                .period_ns = 0,
        };

        object_capability_t cap = { 0 };
        cap.dof = 1;
        cap.max_rate[0] = Q(0.5);
        check(MO_S1_DECLARE_FIRST, "the wheel adapter attaches on a declared wire",
              object_describe(w, &cap) && wheel_attach(w, &wa));

        motion_event_t ev = {
                .wire = w,
                .frame = FRAME_WORLD,
                .issued_at_ns = 0,
                .duration_ns = UINT64_MAX,
                .dof = 1,
                .motion = { Q(1), 0, 0, 0, 0, 0 },
        };
        check(MO_S2_REFUSE_NOT_CLAMP, "over-limit is refused, not clamped",
              base_apply(0, &ev) == MOTION_E_LIMIT);

        ev.motion[0] = Q(0.4);
        check(MO_D1_SET_VELOCITY, "within-limit command is accepted",
              base_apply(object_now_ns(), &ev) == MOTION_OK);

        object_state_t before;
        object_state(w, &before);
        step(1000000);
        object_state_t after;
        object_state(w, &after);
        check(MO_S7_FIRST_SIGHTING_SCHEDULES, "first sighting only schedules",
              after.position[0] == before.position[0]);
        step(1000000);
        step(1000000);
        object_state(w, &after);

        object_device_status_t st;
        check(MO_D1_SET_VELOCITY, "the driver received converted counts",
              object_device_status(w, &st) && st.dispatch == OBJECT_DISPATCH_ACCEPTED &&
              st.command_sequence >= 1);
        check(MO_S3_MEASURED_IS_INDEPENDENT, "measured motion is the encoder, not the command",
              after.linear[0] != ev.motion[0]);

        motion_fixed_t kept = after.linear[0];
        motor.fail = true;
        step(1000000);
        object_state(w, &after);
        check(MO_S4_FAILURE_IS_HONEST, "a failed read keeps the last measurement",
              after.linear[0] == kept);
        motor.fail = false;

        object_detach_device(w);
        wheel_detach(w, &wa);
        object_unplug(w);
        wire_t again = object_plug(1, 1000000);
        check(MO_S8_HOT_PLUG_SAFE, "a reused slot inherits no device",
              again != WIRE_NONE && !object_has_device(again));
        object_unplug(again);
}

/* S-1, S-2, S-3, S-4, S-7, S-8 against the shipped joint adapter. */
static void run_joint(void)
{
        dut = "joint_adapter";
        base_init();
        object_init();

        wire_t w = object_plug(6, 1000000);
        printf("\n--- device under test: %s ---\n", dut);

        joint_params_t p = {
                .counts_per_rad = Q(1000),
                .zero_counts = 0,
                .invert = false,
        };
        fake_motor_t motor = {
                .counts_per_s = 0,
                .encoder = 0,
                .per_tick = Q(1),
                .fail = false,
        };
        joint_adapter_t ja = {
                .params = p,
                .motor_set_counts = fake_set,
                .encoder_read = fake_enc,
                .ctx = &motor,
                .last_counts = 0,
                .last_sample_ns = 0,
                .primed = false,
                .period_ns = 0,
        };

        object_capability_t cap = { 0 };
        cap.dof = 6;
        cap.max_rate[5] = Q(0.5);
        check(MO_S1_DECLARE_FIRST, "the joint adapter attaches on a declared wire",
              object_describe(w, &cap) && joint_attach(w, &ja));

        motion_event_t ev = {
                .wire = w,
                .frame = FRAME_WORLD,
                .issued_at_ns = 0,
                .duration_ns = UINT64_MAX,
                .dof = 6,
                .motion = { 0, 0, 0, 0, 0, Q(2) },
        };
        check(MO_S2_REFUSE_NOT_CLAMP, "over-limit angular command is refused",
              base_apply(0, &ev) == MOTION_E_LIMIT);

        ev.motion[5] = Q(0.4);
        check(MO_D1_SET_VELOCITY, "within-limit command is accepted",
              base_apply(object_now_ns(), &ev) == MOTION_OK);

        object_state_t before;
        object_state(w, &before);
        step(1000000);
        object_state_t after;
        object_state(w, &after);
        check(MO_S7_FIRST_SIGHTING_SCHEDULES, "first sighting only schedules",
              after.angular[2] == before.angular[2]);
        step(1000000);
        step(1000000);
        object_state(w, &after);

        object_device_status_t st;
        check(MO_D1_SET_VELOCITY, "the joint driver received converted counts",
              object_device_status(w, &st) && st.dispatch == OBJECT_DISPATCH_ACCEPTED);
        check(MO_S3_MEASURED_IS_INDEPENDENT, "measured angular rate is not the command",
              after.angular[2] != ev.motion[5]);

        motion_fixed_t kept = after.angular[2];
        motor.fail = true;
        step(1000000);
        object_state(w, &after);
        check(MO_S4_FAILURE_IS_HONEST, "a failed read keeps the last angular rate",
              after.angular[2] == kept);
        motor.fail = false;

        object_detach_device(w);
        joint_detach(w, &ja);
        object_unplug(w);
        wire_t again = object_plug(6, 1000000);
        check(MO_S8_HOT_PLUG_SAFE, "a reused slot inherits no device",
              again != WIRE_NONE && !object_has_device(again));
        object_unplug(again);
}

int main(void)
{
        printf("\n=== DONOS-MO-1 against the shipped adapters ===\n");
        run_wheel();
        run_joint();
        printf("\n  adapter conformance failures = %u\n", failures);
        return failures ? 1 : 0;
}
