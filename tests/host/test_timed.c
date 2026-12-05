/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_timed.c — object-side timed motion, with no state added to the base.
 *
 * The fake driver is deliberately independent from the command: acceptance,
 * measured motion and feedback availability are controlled separately. Every
 * transition is checked both through object_timed_status() and the values the
 * driver actually received.
 */
#include "../../base/base.c"
#include "../../base/fixed.c"
#include "../../base/quat.c"
#include "../../base/object.c"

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

typedef struct {
        motion_fixed_t measured;
        motion_fixed_t measured_angular;
        motion_fixed_t last_linear;
        motion_fixed_t last_angular;
        u32 set_calls;
        u32 sample_calls;
        bool fail_set;
        bool fail_sample;
} fake_device_t;

static bool fake_set(void *ctx, const motion_fixed_t linear[3],
                     const motion_fixed_t angular[3])
{
        fake_device_t *d = ctx;
        d->set_calls++;
        d->last_linear = linear[0];
        d->last_angular = angular[2];
        return !d->fail_set;
}

static bool fake_sample(void *ctx, object_state_t *out)
{
        fake_device_t *d = ctx;
        d->sample_calls++;
        if (d->fail_sample)
                return false;
        for (u8 i = 0; i < 3; i++) {
                out->position[i] = 0;
                out->linear[i] = 0;
                out->angular[i] = 0;
        }
        for (u8 i = 0; i < 4; i++)
                out->orientation[i] = 0;
        out->linear[0] = d->measured;
        out->angular[2] = d->measured_angular;
        return true;
}

static const motion_device_ops_t fake_ops = {
        .set_velocity = fake_set,
        .sample = fake_sample,
};

static const motion_device_ops_t no_sample_ops = {
        .set_velocity = fake_set,
};

static const motion_device_ops_t no_set_ops = {
        .sample = fake_sample,
};

static wire_t setup(fake_device_t *d)
{
        base_init();
        object_init();
        wire_t w = object_plug(1, MS(1));
        object_attach_device(w, &fake_ops, d);
        return w;
}

static motion_status_t command(wire_t w, motion_fixed_t speed, wire_t frame)
{
        motion_event_t ev = {
                .wire = w,
                .frame = frame,
                .issued_at_ns = object_now_ns(),
                .duration_ns = UINT64_MAX - object_now_ns(),
                .dof = 1,
                .motion = { speed, 0, 0, 0, 0, 0 },
        };
        return base_apply(object_now_ns(), &ev);
}

static void advance(u64 delta_ns)
{
        u32 stepped = 0;
        object_run(object_now_ns() + delta_ns, &stepped);
}

static object_stop_rule_t rule(u64 hold_ns, u64 age_ns)
{
        object_stop_rule_t r = {
                .linear_speed_max = Q(0.05),
                .angular_speed_max = Q(0.05),
                .hold_ns = hold_ns,
                .max_sample_age_ns = age_ns,
        };
        return r;
}

static void test_normal_stop(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(MS(2), MS(2));
        object_timed_status_t t;

        check("a timed task arms the accepted command",
              command(w, Q(1), FRAME_WORLD) == MOTION_OK &&
              object_timed_start(w, MS(3), &r) &&
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_ARMED &&
              t.command_sequence == 1 && t.run_ns == MS(3));
        advance(MS(1));
        check("first sighting does not start the timer", d.set_calls == 0 &&
              object_timed_status(w, &t) && t.started_at_ns == 0);
        advance(MS(1));
        check("first driver acceptance starts the deadline",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_RUNNING &&
              t.started_at_ns == MS(2) && t.deadline_ns == MS(5) &&
              d.last_linear == Q(1));
        advance(MS(1));
        advance(MS(1));
        check("the command remains nonzero before the deadline",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_RUNNING &&
              d.last_linear == Q(1));
        advance(MS(1));
        check("expiry requests zero and records driver acceptance separately",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_ZERO_ACCEPTED && t.expired_at_ns == MS(5) &&
              t.zero_requested_at_ns == MS(5) && t.zero_accepted_at_ns == MS(5) &&
              t.confirmed_stop_at_ns == 0 && d.last_linear == 0);
        d.measured = 0;
        advance(MS(1));
        check("one fresh quiet sample begins the hold interval",
              object_timed_status(w, &t) && t.stop_since_ns == MS(6) &&
              t.confirmed_stop_at_ns == 0);
        advance(MS(1));
        check("the hold interval is not shortened",
              object_timed_status(w, &t) && t.confirmed_stop_at_ns == 0);
        advance(MS(1));
        check("fresh quiet feedback for the full hold confirms rest",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_CONFIRMED_STOP &&
              t.confirmed_stop_at_ns == MS(8) && object_motion(w, 0) == 0);
}

static void test_delayed_acceptance(void)
{
        fake_device_t d = { .measured = Q(1), .fail_set = true };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(0, MS(1));
        object_timed_status_t t;

        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(2), &r);
        advance(MS(1));
        advance(MS(1));
        check("a refused first dispatch does not start the deadline",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_ARMED &&
              t.started_at_ns == 0 && d.last_linear == Q(1));
        d.fail_set = false;
        advance(MS(1));
        check("a later first acceptance starts from that later instant",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_RUNNING &&
              t.started_at_ns == MS(3) && t.deadline_ns == MS(5));
}

static void test_zero_refusal_and_feedback_loss(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(0, 0);
        object_timed_status_t t;

        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(1), &r);
        advance(MS(1));
        advance(MS(1));
        d.fail_set = true;
        advance(MS(1));
        check("driver refusal of zero is not reported as accepted or stopped",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_ZERO_REQUESTED &&
              t.zero_requested_at_ns == MS(3) && t.zero_accepted_at_ns == 0 &&
              t.confirmed_stop_at_ns == 0);
        d.measured = 0;
        d.fail_sample = true;
        advance(MS(1));
        check("even a historical zero cannot confirm after feedback is lost",
              object_timed_status(w, &t) && t.confirmed_stop_at_ns == 0 &&
              t.stop_since_ns == 0);
        d.fail_set = false;
        d.fail_sample = false;
        advance(MS(1));
        check("zero acceptance plus fresh feedback confirms after recovery",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_CONFIRMED_STOP &&
              t.zero_accepted_at_ns == MS(5) && t.confirmed_stop_at_ns == MS(5));
}

static void test_hold_reset_on_failed_sample(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(MS(2), MS(2));
        object_timed_status_t t;

        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(1), &r);
        advance(MS(1));
        advance(MS(1));
        d.measured = 0;
        advance(MS(1));
        check("quiet feedback has started the hold",
              object_timed_status(w, &t) && t.stop_since_ns == MS(3));
        d.fail_sample = true;
        advance(MS(1));
        check("a failed sample resets the quiet hold",
              object_timed_status(w, &t) && t.stop_since_ns == 0 &&
              t.confirmed_stop_at_ns == 0);
        d.fail_sample = false;
        advance(MS(1));
        advance(MS(1));
        check("the full hold must elapse again after recovery",
              object_timed_status(w, &t) && t.confirmed_stop_at_ns == 0);
        advance(MS(1));
        check("confirmation follows the restarted hold",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_CONFIRMED_STOP &&
              t.confirmed_stop_at_ns == MS(7));
}

static void test_broken_frame(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        wire_t parent = object_plug(1, MS(1));
        wire_t ancestor = object_plug(1, MS(1));
        object_stop_rule_t r = rule(0, MS(1));
        object_timed_status_t t;

        command(parent, 0, ancestor);
        command(w, Q(1), parent);
        object_timed_start(w, MS(4), &r);
        advance(MS(1));
        advance(MS(1));
        check("the relative task starts on a valid chain",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_RUNNING);
        u32 calls = d.set_calls;
        object_unplug(ancestor);
        wire_t replacement = object_plug(1, MS(1));
        advance(MS(1));
        check("a broken ancestor interrupts the task and suppresses dispatch",
              replacement != ancestor && object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_INTERRUPTED &&
              t.interrupted_by == OBJECT_TIMED_E_FRAME && d.set_calls == calls);
}

static void test_replacement_and_device_change(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(0, MS(1));
        object_timed_status_t t;

        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(10), &r);
        advance(MS(1));
        advance(MS(1));
        check("a new command interrupts the old task before dispatch",
              command(w, Q(2), FRAME_WORLD) == MOTION_OK &&
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_INTERRUPTED &&
              t.interrupted_by == OBJECT_TIMED_E_REPLACED &&
              t.command_sequence == 1);
        check("a replacement task binds the new command sequence",
              object_timed_start(w, MS(20), &r) &&
              object_timed_status(w, &t) && t.command_sequence == 2);
        advance(MS(1));
        for (u8 i = 0; i < 12; i++)
                advance(MS(1));
        check("the old deadline cannot zero the replacement command",
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_RUNNING &&
              d.last_linear == Q(2));

        fake_device_t other = { .measured = Q(2) };
        check("replacing the device interrupts the active task",
              object_attach_device(w, &fake_ops, &other) &&
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_INTERRUPTED &&
              t.interrupted_by == OBJECT_TIMED_E_DEVICE);
        object_device_status_t ds;
        check("the replacement device inherits no feedback validity",
              object_device_status(w, &ds) && !ds.sample_valid);
}

static void test_overflow_rollback_and_cancel(void)
{
        fake_device_t d = { .measured = Q(1) };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(0, MS(1));
        object_timed_status_t t;
        u32 stepped = 0;

        command(w, Q(1), FRAME_WORLD);
        check("a maximal duration can arm at time zero",
              object_timed_start(w, UINT64_MAX, &r));
        advance(MS(1));
        advance(MS(1));
        check("deadline overflow interrupts before nonzero dispatch",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_INTERRUPTED &&
              t.interrupted_by == OBJECT_TIMED_E_DEADLINE_OVERFLOW &&
              d.set_calls == 0);
        object_device_status_t ds;
        check("overflow has its own dispatch result",
              object_device_status(w, &ds) &&
              ds.dispatch == OBJECT_DISPATCH_BLOCKED_TIMED);
        object_timed_state_t state = t.state;
        check("time rollback leaves the timed state untouched",
              object_run(object_now_ns() - 1, &stepped) ==
                      OBJECT_RUN_E_CLOCK_ROLLBACK &&
              object_timed_status(w, &t) && t.state == state);

        fake_device_t d2 = { 0 };
        w = setup(&d2);
        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(2), &r);
        check("cancelling a timer does not alter the command",
              object_timed_cancel(w) && object_motion(w, 0) == Q(1) &&
              object_timed_status(w, &t) && t.state == OBJECT_TIMED_NONE);
}

static void test_invalid_requests(void)
{
        fake_device_t d = { 0 };
        wire_t w = setup(&d);
        object_stop_rule_t r = rule(0, MS(1));
        object_timed_status_t t;

        check("a timer needs an accepted command", !object_timed_start(w, MS(1), &r));
        command(w, Q(1), FRAME_WORLD);
        check("zero duration is refused", !object_timed_start(w, 0, &r));
        check("a null stop rule is refused", !object_timed_start(w, MS(1), 0));
        r.linear_speed_max = -1;
        check("a negative speed threshold is refused",
              !object_timed_start(w, MS(1), &r));
        r = rule(0, MS(1));
        check("a valid request succeeds", object_timed_start(w, MS(1), &r));
        check("a second arm cannot extend an active task",
              !object_timed_start(w, MS(100), &r));
        check("a null status output is refused", !object_timed_status(w, 0));
        check("a null wire status is refused", !object_timed_status(WIRE_NONE, &t));

        w = setup(&d);
        object_attach_device(w, &no_sample_ops, &d);
        command(w, Q(1), FRAME_WORLD);
        check("a timer requires independent feedback",
              !object_timed_start(w, MS(1), &r));

        w = setup(&d);
        object_attach_device(w, &no_set_ops, &d);
        command(w, Q(1), FRAME_WORLD);
        object_timed_start(w, MS(1), &r);
        advance(MS(1));
        advance(MS(1));
        check("a missing write callback interrupts the task",
              object_timed_status(w, &t) &&
              t.state == OBJECT_TIMED_INTERRUPTED &&
              t.interrupted_by == OBJECT_TIMED_E_NO_CALLBACK);
}

int main(void)
{
        printf("\n=== timed motion: expiry, zero request, independent rest ===\n");
        test_normal_stop();
        test_delayed_acceptance();
        test_zero_refusal_and_feedback_loss();
        test_hold_reset_on_failed_sample();
        test_broken_frame();
        test_replacement_and_device_change();
        test_overflow_rollback_and_cancel();
        test_invalid_requests();
        printf("\n  timed-motion host failures = %u\n", failures);
        return failures ? 1 : 0;
}
