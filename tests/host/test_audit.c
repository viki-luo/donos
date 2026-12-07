/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_audit.c — regressions for four defects found by review.
 *
 * 1. A device that reports a non-unit quaternion must not become valid
 *    feedback: rotating a vector with it silently scales that vector, so a
 *    child resolving through such a frame gets a wrong world velocity.
 * 2. fixed_atan2() must not negate INT64_MIN (signed overflow, and a
 *    possible infinite recursion when the negation wraps back).
 * 3. Inverted adapters must refuse INT64_MIN instead of overflowing.
 * 4. Replacing a device must invalidate a stop confirmed by the old one.
 */
#include "../../base/base.c"
#include "../../base/fixed.c"
#include "../../base/quat.c"
#include "../../base/object.c"
#include "../../drivers/motion/wheel_adapter.c"
#include "../../drivers/motion/joint_adapter.c"

#include <stdint.h>
#include <stdio.h>

#define Q(v) ((motion_fixed_t)((v) * 4294967296.0))
#define MS(v) ((u64)(v) * 1000000ULL)

static unsigned failures;

static void check(const char *what, int ok)
{
        printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok)
                failures++;
}

/* ---- 1. a device whose pose is not a rotation ---- */

typedef struct {
        bool bad_pose;
        motion_fixed_t measured;
} pose_device_t;

static bool pose_set(void *ctx, const motion_fixed_t linear[3],
                     const motion_fixed_t angular[3])
{
        (void)ctx;
        (void)linear;
        (void)angular;
        return true;
}

static bool pose_sample(void *ctx, object_state_t *out)
{
        pose_device_t *d = ctx;

        for (u8 i = 0; i < 3; i++) {
                out->position[i] = 0;
                out->linear[i] = 0;
                out->angular[i] = 0;
        }
        for (u8 i = 0; i < 4; i++)
                out->orientation[i] = 0;
        out->linear[0] = d->measured;
        if (d->bad_pose)
                out->orientation[1] = Q(2);   /* not a unit quaternion */
        return true;
}

static const motion_device_ops_t pose_ops = {
        .set_velocity = pose_set,
        .sample = pose_sample,
};

static void test_bad_pose_rejected(void)
{
        pose_device_t dev = { .bad_pose = true, .measured = Q(1) };
        wire_t parent = object_plug(6, MS(1));
        wire_t child = object_plug(6, MS(1));

        check("the pose fixture plugs", parent != WIRE_NONE && child != WIRE_NONE);
        check("the faulty device attaches",
              object_attach_device(parent, &pose_ops, &dev));

        motion_event_t pe = {
                .wire = parent, .frame = FRAME_WORLD, .issued_at_ns = 0,
                .duration_ns = UINT64_MAX, .dof = 6,
                .motion = { 0, 0, 0, 0, 0, 0 },
        };
        motion_event_t ce = {
                .wire = child, .frame = parent, .issued_at_ns = 0,
                .duration_ns = UINT64_MAX, .dof = 6,
                .motion = { 0, Q(1), 0, 0, 0, 0 },
        };
        check("both commands are accepted",
              base_apply(0, &pe) == MOTION_OK && base_apply(0, &pe) == MOTION_OK &&
              base_apply(0, &ce) == MOTION_OK);

        u32 stepped = 0;
        object_run(MS(1), &stepped);
        object_run(MS(2), &stepped);

        object_device_status_t status;
        check("a non-unit pose is not accepted as feedback",
              object_device_status(parent, &status) &&
              status.sample == OBJECT_SAMPLE_FAILED && !status.sample_valid);
        object_state_t st;
        check("the bad pose never reaches the object state",
              object_state(parent, &st) && st.orientation[1] == 0);
        motion_fixed_t world[MOTION_DOF_MAX];
        check("the child still resolves without the bad frame",
              object_resolve(child, world) == OBJECT_RESOLVE_OK &&
              world[1] == Q(1));
}

/* ---- 2. atan2 at the representable boundary ---- */

static void test_atan2_extremes(void)
{
        motion_fixed_t out = 0;
        motion_fixed_t deviation = 0;

        check("atan2 refuses to negate INT64_MIN",
              fixed_atan2(0, INT64_MIN, &out) == FIXED_OK);
        /* atan2(0, negative) is ±π, not ±π/2; ±π/2 is the x == 0 case. */
        check("atan2(0, INT64_MIN) lands on -pi within 1e-4",
              fixed_sub_checked(out, -FIXED_PI, &deviation) == FIXED_OK &&
              (deviation < 0 ? -deviation : deviation) < Q(0.0001));
        check("atan2 handles INT64_MIN on both axes",
              fixed_atan2(INT64_MIN, INT64_MIN, &out) == FIXED_OK);
        check("atan2 handles INT64_MAX on both axes",
              fixed_atan2(INT64_MAX, INT64_MAX, &out) == FIXED_OK);
        check("atan2 refuses the undefined origin",
              fixed_atan2(0, 0, &out) == FIXED_E_INVAL);
}

/* ---- 3. inverted adapters at the negation boundary ---- */

static void test_inverted_adapters(void)
{
        wheel_params_t wp = {
                .radius = Q(1), .gear_ratio = Q(1), .counts_per_rev = Q(1),
                .invert = true,
        };
        joint_params_t jp = {
                .counts_per_rad = Q(1), .zero_counts = 0, .invert = true,
        };
        motion_fixed_t out = 0;
        motion_fixed_t expect = 0;
        motion_fixed_t deviation = 0;
        motion_fixed_t joint_out = 0;
        motion_fixed_t wheel_out = 0;
        motion_fixed_t joint_angle = 0;

        check("an inverted wheel refuses INT64_MIN",
              !wheel_speed_to_counts(&wp, INT64_MIN, &wheel_out));
        /* A wrapped conversion would also report success, so pin the value. */
        check("a refused inverted wheel leaves no wrapped value",
              wheel_out == 0);
        check("an inverted joint refuses INT64_MIN",
              !joint_speed_to_counts(&jp, INT64_MIN, &joint_out));
        check("a refused inverted joint leaves no wrapped value",
              joint_out == 0);
        check("an inverted joint angle refuses INT64_MIN",
              !joint_counts_to_angle(&jp, INT64_MIN, &joint_angle));
        check("a refused inverted joint angle leaves no wrapped value",
              joint_angle == 0);
        /* counts/s for 1 m/s at radius 1 is 1/(2π), then inverted. */
        check("an inverted wheel still converts ordinary values",
              wheel_speed_to_counts(&wp, Q(1), &out) == true &&
              fixed_neg_checked((motion_fixed_t)((s64)Q_ONE * 100 / 628),
                                &expect) == FIXED_OK);
        check("an inverted wheel value stays negative within 1%",
              fixed_sub_checked(out, expect, &deviation) == FIXED_OK &&
              (deviation < 0 ? -deviation : deviation) < -expect / 32);
        check("an inverted joint still converts ordinary values",
              joint_speed_to_counts(&jp, Q(1), &out) && out == -Q(1));
        check("negation refuses INT64_MIN directly",
              fixed_neg_checked(INT64_MIN, &out) == FIXED_E_OVERFLOW);
        check("negation handles ordinary values",
              fixed_neg_checked(Q(2), &out) == FIXED_OK && out == -Q(2));
}

/* ---- 4. a device change invalidates the old stop confirmation ---- */

typedef struct {
        motion_fixed_t measured;
} plain_device_t;

static bool plain_set(void *ctx, const motion_fixed_t linear[3],
                      const motion_fixed_t angular[3])
{
        (void)ctx;
        (void)linear;
        (void)angular;
        return true;
}

static bool plain_sample(void *ctx, object_state_t *out)
{
        plain_device_t *d = ctx;

        for (u8 i = 0; i < 3; i++) {
                out->position[i] = 0;
                out->linear[i] = 0;
                out->angular[i] = 0;
        }
        for (u8 i = 0; i < 4; i++)
                out->orientation[i] = 0;
        out->linear[0] = d->measured;
        return true;
}

static const motion_device_ops_t plain_ops = {
        .set_velocity = plain_set,
        .sample = plain_sample,
};

static void test_device_change_drops_stop(void)
{
        plain_device_t old_dev = { .measured = Q(1) };
        plain_device_t new_dev = { .measured = Q(5) };
        wire_t w = object_plug(1, MS(1));

        check("the soak fixture plugs", w != WIRE_NONE);
        check("the first device attaches",
              object_attach_device(w, &plain_ops, &old_dev));

        motion_event_t ev = {
                .wire = w, .frame = FRAME_WORLD, .issued_at_ns = 0,
                .duration_ns = UINT64_MAX, .dof = 1,
                .motion = { Q(1), 0, 0, 0, 0, 0 },
        };
        check("the timed command is accepted", base_apply(0, &ev) == MOTION_OK);
        object_stop_rule_t rule = {
                .linear_speed_max = Q(0.05), .angular_speed_max = Q(0.05),
                .hold_ns = 0, .max_sample_age_ns = 0,
        };
        check("the timed task arms", object_timed_start(w, MS(1), &rule));

        u32 stepped = 0;
        object_run(MS(1), &stepped);
        object_run(MS(2), &stepped);
        old_dev.measured = 0;
        object_run(MS(3), &stepped);

        object_timed_status_t before;
        check("the old device confirms the stop",
              object_timed_status(w, &before) &&
              before.state == OBJECT_TIMED_CONFIRMED_STOP &&
              before.confirmed_stop_at_ns != 0);

        check("the replacement device attaches",
              object_attach_device(w, &plain_ops, &new_dev));
        object_timed_status_t after;
        check("the old stop confirmation does not survive the device change",
              object_timed_status(w, &after) &&
              after.state == OBJECT_TIMED_INTERRUPTED &&
              after.interrupted_by == OBJECT_TIMED_E_DEVICE &&
              after.confirmed_stop_at_ns == 0);
        object_device_status_t status;
        check("the new device inherits no feedback validity",
              object_device_status(w, &status) && !status.sample_valid);
}

int main(void)
{
        setvbuf(stdout, 0, _IONBF, 0);
        printf("\n=== audit regressions: pose, overflow, device change ===\n");

        base_init();
        object_init();
        test_bad_pose_rejected();

        base_init();
        object_init();
        test_atan2_extremes();

        test_inverted_adapters();

        base_init();
        object_init();
        test_device_change_drops_stop();

        printf("\n  audit host failures = %u\n", failures);
        return failures ? 1 : 0;
}
