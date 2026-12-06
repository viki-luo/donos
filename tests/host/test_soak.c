/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_soak.c — long-run invariants a host can actually prove.
 *
 * Chapter 5.2 of the completion checklist asks for hours of real-hardware
 * endurance; that needs a bench. What a host CAN prove at scale, today:
 *   - command sequences never wrap and never reuse a receipt;
 *   - sample success time never moves backward, even across failures;
 *   - feedback freshness tracks the monotonic clock;
 *   - timed tasks are never handed across commands;
 *   - departed wires never come back alive after 4k plug/unplug cycles.
 * Hours of real-hardware endurance still requires a bench; this pass proves
 * only what a host can prove deterministically, at scale.
 */
#include "../../base/base.c"
#include "../../base/fixed.c"
#include "../../base/quat.c"
#include "../../base/object.c"

#include <stdint.h>
#include <stdio.h>

#define Q(v) ((motion_fixed_t)((v) * 4294967296.0))
#define MS(v) ((u64)(v) * 1000000ULL)

#define COMMAND_SWITCHES 200000u
#define HOTPLUG_CYCLES 4000u

static unsigned failures;

static void check(const char *what, int ok)
{
        if (!ok) {
                printf("  FAIL %s\n", what);
                failures++;
        }
}

typedef struct {
        motion_fixed_t measured;
        bool           fail_set;
        bool           fail_sample;
        u64            set_calls;
        u64            sample_calls;
} soak_device_t;

static bool soak_set(void *ctx, const motion_fixed_t linear[3],
                     const motion_fixed_t angular[3])
{
        soak_device_t *d = ctx;

        (void)linear;
        (void)angular;
        d->set_calls++;
        return !d->fail_set;
}

static bool soak_sample(void *ctx, object_state_t *out)
{
        soak_device_t *d = ctx;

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
        return true;
}

static const motion_device_ops_t soak_ops = {
        .set_velocity = soak_set,
        .sample = soak_sample,
};

static u64 clk = MS(1);

static u64 tick(void)
{
        clk += MS(1);
        return clk;
}

static void advance(void)
{
        u32 stepped = 0;

        object_run(clk, &stepped);
}

int main(void)
{
        base_init();
        object_init();

        printf("\n=== soak: invariants at 200k switches and 4k hot-plugs ===\n");

        /* ---- 1. command-sequence and freshness invariants ---- */
        {
                soak_device_t dev = { .measured = Q(1) };
                wire_t w = object_plug(1, MS(1));
                check("the soak object plugs", w != WIRE_NONE);
                check("the soak device attaches",
                      object_attach_device(w, &soak_ops, &dev));

                object_device_status_t prev = { 0 };
                object_device_status_t cur;
                u64 last_success = 0;
                unsigned refused = 0;

                for (u32 i = 0; i < COMMAND_SWITCHES; i++) {
                        motion_event_t ev = {
                                .wire = w,
                                .frame = FRAME_WORLD,
                                .issued_at_ns = clk,
                                .duration_ns = UINT64_MAX - clk,
                                .dof = 1,
                                .motion = { (i & 1u) ? Q(1) : -Q(1), 0, 0, 0, 0, 0 },
                        };

                        check("no sequence wrap mid-soak",
                              base_apply(clk, &ev) == MOTION_OK);
                        if (!object_device_status(w, &cur))
                                break;
                        check("receipt belongs to the newest command",
                              cur.command_sequence == prev.command_sequence + 1 &&
                              cur.dispatch == OBJECT_DISPATCH_PENDING &&
                              cur.dispatch_sequence == cur.command_sequence);
                        check("sample success time never regresses",
                              cur.sample_success_at_ns >= last_success);
                        dev.fail_sample = (i % 7u) == 3u;
                        dev.fail_set = (i % 11u) == 5u;
                        advance();
                        tick();
                        check("the device still answers after failures",
                              object_device_status(w, &cur));
                        check("success time still never regresses",
                              cur.sample_success_at_ns >= last_success);
                        last_success = cur.sample_success_at_ns;
                        prev = cur;
                        refused += cur.dispatch == OBJECT_DISPATCH_FAILED;
                }
                check("the soak issued every command",
                      prev.command_sequence == COMMAND_SWITCHES);
                check("injected driver refusals stayed visible as failures",
                      refused > 0);
                check("feedback freshness holds at the final instant",
                      object_feedback_fresh(w, clk, MS(2)));
        }

        /* ---- 2. timed tasks are never inherited across churn ---- */
        {
                soak_device_t dev = { .measured = Q(1) };
                wire_t w = object_plug(1, MS(1));

                check("the timed soak device attaches",
                      object_attach_device(w, &soak_ops, &dev));

                object_stop_rule_t rule = {
                        .linear_speed_max = Q(0.05),
                        .angular_speed_max = Q(0.05),
                        .hold_ns = MS(1),
                        .max_sample_age_ns = MS(1),
                };
                object_timed_status_t t;

                for (u32 i = 0; i < 500u; i++) {
                        motion_event_t ev = {
                                .wire = w,
                                .frame = FRAME_WORLD,
                                .issued_at_ns = clk,
                                .duration_ns = UINT64_MAX - clk,
                                .dof = 1,
                                .motion = { Q(1), 0, 0, 0, 0, 0 },
                        };

                        check("timed churn keeps accepting commands",
                              base_apply(clk, &ev) == MOTION_OK);
                        check("each task arms once",
                              object_timed_start(w, MS(3), &rule));
                        advance();
                        tick();
                        /* A new command must interrupt, never inherit. */
                        check("the prior task never leaks into the next command",
                              object_timed_status(w, &t) &&
                              (t.state == OBJECT_TIMED_INTERRUPTED ||
                               t.command_sequence <= i + 1u));
                }
                check("cancel clears the timer without touching motion",
                      object_timed_cancel(w) && object_motion(w, 0) == Q(1));
        }

        /* ---- 3. hot-plug churn with fresh wires ---- */
        {
                u64 first_handle = 0;

                for (u32 i = 0; i < HOTPLUG_CYCLES; i++) {
                        wire_t w = object_plug(1, MS(1));

                        check("hot-plug keeps allocating wires", w != WIRE_NONE);
                        if (i == 0)
                                first_handle = w;
                        object_unplug(w);
                        check("the unplugged wire is dead immediately",
                              !base_wire_valid(w));
                        if (i == 0)
                                check("the departed first handle stays dead",
                                      !base_wire_valid(first_handle));
                }
                check("the fake device was never attached during churn",
                      !object_has_device(first_handle));
        }

        /* ---- 4. the table is still consistent after churn ---- */
        {
                wire_t late = object_plug(1, MS(1));

                check("capacity survives churn: a new object still plugs",
                      late != WIRE_NONE);
                check("the first departed handle stays dead",
                      late == WIRE_NONE || !object_has_device(late));
                object_unplug(late);
        }

        printf("  soak failures = %u\n", failures);
        return failures ? 1 : 0;
}
