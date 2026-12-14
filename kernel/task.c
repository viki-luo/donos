/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/task.c — R3 位置任务 + R4 本地安全保护
 *
 * 大脑一次性提交目标后，执行层独立驱动物件到位并停止。R4 增加
 * 可选保护：整体超时、堵转、反馈失效与自述行程限位。故障锁存后
 * 只请求停止；只有停止请求之后的新鲜零速反馈才能确认停止。
 */
#include "task.h"

#include <stddef.h>

static motion_fixed_t absfx(motion_fixed_t v)
{
        return v < 0 ? -v : v;
}

static u64 elapsed_ns(u64 now_ns, u64 since_ns)
{
        return now_ns >= since_ns ? now_ns - since_ns : 0;
}

static bool safety_enabled(const kernel_task_t *t)
{
        return t->task_timeout_ns || t->stall_timeout_ns ||
               t->max_sample_age_ns;
}

void kernel_task_init(kernel_task_t *t)
{
        t->wire = WIRE_NONE;
        t->period_ns = 0;
        t->target = 0;
        t->tolerance = 0;
        t->max_rate = 0;
        t->settle = 0;
        t->done = false;
        t->task_timeout_ns = 0;
        t->stall_timeout_ns = 0;
        t->max_sample_age_ns = 0;
        t->started_at_ns = 0;
        t->last_progress_ns = 0;
        t->last_position = 0;
        t->have_position = false;
        t->fault = KERNEL_TASK_FAULT_NONE;
        t->stop_requested = false;
        t->stop_requested_at_ns = 0;
        t->stop_confirmed = false;
        t->stop_confirmed_at_ns = 0;
        t->stop_unconfirmed = false;
}

bool kernel_task_set_safety(kernel_task_t *t, u64 task_timeout_ns,
                            u64 stall_timeout_ns, u64 max_sample_age_ns)
{
        if (t == NULL)
                return false;
        t->task_timeout_ns = task_timeout_ns;
        t->stall_timeout_ns = stall_timeout_ns;
        t->max_sample_age_ns = max_sample_age_ns;
        return true;
}

bool kernel_task_start(kernel_task_t *t, wire_t wire, u64 period_ns,
                       motion_fixed_t target, motion_fixed_t tolerance,
                       motion_fixed_t max_rate)
{
        object_capability_t cap;

        if (t == NULL || wire == WIRE_NONE || period_ns == 0)
                return false;
        if (max_rate <= 0 || tolerance <= 0)
                return false;

        t->wire = wire;
        t->period_ns = period_ns;
        t->target = target;
        t->tolerance = tolerance;
        t->max_rate = max_rate;
        t->settle = 0;
        t->done = false;
        t->started_at_ns = object_now_ns();
        t->last_progress_ns = t->started_at_ns;
        t->last_position = 0;
        t->have_position = false;
        t->fault = KERNEL_TASK_FAULT_NONE;
        t->stop_requested = false;
        t->stop_requested_at_ns = 0;
        t->stop_confirmed = false;
        t->stop_confirmed_at_ns = 0;
        t->stop_unconfirmed = false;

        /* 行程限位在任务受理处生效：目标本来就不合法时不启动运动。 */
        if (object_capability(wire, &cap) && cap.dof > 0 &&
            (cap.limit_min[0] != 0 || cap.limit_max[0] != 0) &&
            (target < cap.limit_min[0] || target > cap.limit_max[0])) {
                t->fault = KERNEL_TASK_FAULT_LIMIT;
                return false;
        }
        return true;
}

static void submit_cmd(kernel_task_t *t, u64 now_ns, motion_fixed_t rate)
{
        motion_event_t ev;

        ev.wire = t->wire;
        ev.frame = FRAME_WORLD;
        ev.issued_at_ns = now_ns;
        ev.duration_ns = 2 * t->period_ns;
        ev.dof = 1;
        ev.motion[0] = rate;
        base_apply(now_ns, &ev);
}

static void request_stop(kernel_task_t *t, u64 now_ns)
{
        if (t->stop_requested)
                return;
        t->stop_requested = true;
        t->stop_requested_at_ns = now_ns;
        submit_cmd(t, now_ns, 0);
}

static void abort_task(kernel_task_t *t, kernel_task_fault_t fault,
                       u64 now_ns)
{
        if (t->fault != KERNEL_TASK_FAULT_NONE)
                return;
        t->fault = fault;
        t->settle = 0;
        request_stop(t, now_ns);
}

static void update_stop(kernel_task_t *t, u64 now_ns)
{
        object_device_status_t ds;
        object_state_t st;

        if (!t->stop_requested || t->stop_confirmed)
                return;

        if (!object_has_device(t->wire)) {
                /* 无设备的自积分模型：零命令被接受即其停止语义。 */
                if (object_commanded_is_zero(t->wire)) {
                        t->stop_confirmed = true;
                        t->stop_confirmed_at_ns = now_ns;
                }
                return;
        }

        /* 真实/模拟设备：只接受停止请求之后的新鲜零速采样。 */
        if (object_device_status(t->wire, &ds) && ds.sample_valid &&
            ds.sample == OBJECT_SAMPLE_OK &&
            ds.sample_success_at_ns >= t->stop_requested_at_ns &&
            object_feedback_fresh(t->wire, now_ns, t->max_sample_age_ns) &&
            object_state(t->wire, &st) && st.linear[0] == 0) {
                t->stop_confirmed = true;
                t->stop_confirmed_at_ns = now_ns;
                t->stop_unconfirmed = false;
                return;
        }

        if (t->max_sample_age_ns &&
            elapsed_ns(now_ns, t->stop_requested_at_ns) >=
                    t->max_sample_age_ns)
                t->stop_unconfirmed = true;
}

bool kernel_task_step(kernel_task_t *t, u64 now_ns)
{
        object_state_t st;
        motion_fixed_t err, rate;

        if (t == NULL || t->wire == WIRE_NONE)
                return false;
        if (t->fault != KERNEL_TASK_FAULT_NONE) {
                update_stop(t, now_ns);
                return true;
        }
        if (t->done) {
                update_stop(t, now_ns);
                return true;
        }
        if (!object_state(t->wire, &st))
                return true;

        if (safety_enabled(t)) {
                if (t->task_timeout_ns &&
                    elapsed_ns(now_ns, t->started_at_ns) >=
                            t->task_timeout_ns) {
                        abort_task(t, KERNEL_TASK_FAULT_TIMEOUT, now_ns);
                        return true;
                }

                if (object_has_device(t->wire) && t->max_sample_age_ns &&
                    !object_feedback_fresh(t->wire, now_ns,
                                           t->max_sample_age_ns)) {
                        /* 没有新鲜反馈时不继续发非零运动命令。 */
                        if (elapsed_ns(now_ns, t->started_at_ns) >=
                            t->max_sample_age_ns)
                                abort_task(t, KERNEL_TASK_FAULT_FEEDBACK,
                                           now_ns);
                        return true;
                }
        }

        err = t->target - st.position[0];

        if (safety_enabled(t) && t->stall_timeout_ns) {
                if (!t->have_position) {
                        t->have_position = true;
                        t->last_progress_ns = now_ns;
                } else if (st.position[0] != t->last_position) {
                        t->last_progress_ns = now_ns;
                } else if (absfx(err) > t->tolerance &&
                           elapsed_ns(now_ns, t->last_progress_ns) >=
                                   t->stall_timeout_ns) {
                        abort_task(t, KERNEL_TASK_FAULT_STALL, now_ns);
                        return true;
                }
                t->last_position = st.position[0];
        }

        if (absfx(err) <= t->tolerance) {
                request_stop(t, now_ns);
                t->settle++;
                if (t->settle >= 2)
                        t->done = true;
                update_stop(t, now_ns);
                return true;
        }

        t->settle = 0;
        rate = err > 0 ? t->max_rate : -t->max_rate;
        submit_cmd(t, now_ns, rate);
        return true;
}

bool kernel_task_done(const kernel_task_t *t)
{
        return t != NULL && t->done;
}

kernel_task_fault_t kernel_task_fault(const kernel_task_t *t)
{
        return t != NULL ? t->fault : KERNEL_TASK_FAULT_NONE;
}

bool kernel_task_aborted(const kernel_task_t *t)
{
        return t != NULL && t->fault != KERNEL_TASK_FAULT_NONE;
}

bool kernel_task_stop_requested(const kernel_task_t *t)
{
        return t != NULL && t->stop_requested;
}

bool kernel_task_stop_confirmed(const kernel_task_t *t)
{
        return t != NULL && t->stop_confirmed;
}

bool kernel_task_stop_unconfirmed(const kernel_task_t *t)
{
        return t != NULL && t->stop_unconfirmed;
}