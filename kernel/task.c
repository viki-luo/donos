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
        t->target_reached = false;
        t->cancelled = false;
        t->has_limits = false;
        t->limit_min = 0;
        t->limit_max = 0;
        t->rejected_cmds = 0;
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
        bool has_limits = false;
        motion_fixed_t limit_min = 0, limit_max = 0;

        if (t == NULL || wire == WIRE_NONE || period_ns == 0)
                return false;
        if (max_rate <= 0 || tolerance <= 0)
                return false;

        /*
         * 真机前整改：上一任务未释放（停止未确认）时拒绝一切新任务，
         * 与 brainlink 的 BUSY 拒绝同一语义，双保险——在未证明静止
         * 的轴上重新通电不可接受。
         */
        if (kernel_task_active(t))
                return false;

        /*
         * 评审 P1：受理必须事务化。先完成全部校验，最后才写入任务
         * 结构 —— 一个被拒绝的越限目标绝不能覆盖正在执行的合法任务
         * （「拒绝请求不得影响已接受任务」）。限位信息同时保存下来，
         * 供运动全程的连续越限检查使用。
         */
        if (object_capability(wire, &cap) && cap.dof > 0 &&
            (cap.limit_min[0] != 0 || cap.limit_max[0] != 0)) {
                has_limits = true;
                limit_min = cap.limit_min[0];
                limit_max = cap.limit_max[0];
                if (target < limit_min || target > limit_max) {
                        /* 拒绝原因只记录在空闲结构上；活动任务原样保留。 */
                        if (t->wire == WIRE_NONE)
                                t->fault = KERNEL_TASK_FAULT_LIMIT;
                        return false;
                }
        }

        t->wire = wire;
        t->period_ns = period_ns;
        t->target = target;
        t->tolerance = tolerance;
        t->max_rate = max_rate;
        t->settle = 0;
        t->done = false;
        t->target_reached = false;
        t->cancelled = false;
        t->has_limits = has_limits;
        t->limit_min = limit_min;
        t->limit_max = limit_max;
        t->rejected_cmds = 0;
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
        return true;
}

static motion_status_t submit_cmd(kernel_task_t *t, u64 now_ns,
                                  motion_fixed_t rate)
{
        motion_event_t ev;

        ev.wire = t->wire;
        ev.frame = FRAME_WORLD;
        ev.issued_at_ns = now_ns;
        ev.duration_ns = 2 * t->period_ns;
        ev.dof = 1;
        ev.motion[0] = rate;
        /* 评审 P1：派发结果必须回到任务状态，不能再默默丢弃。 */
        return base_apply(now_ns, &ev);
}

static void request_stop(kernel_task_t *t, u64 now_ns)
{
        if (t->stop_requested)
                return;   /* 首次请求时刻不覆盖：其后才有资格确认停止 */
        t->stop_requested = true;
        t->stop_requested_at_ns = now_ns;
}

static void update_stop(kernel_task_t *t, u64 now_ns)
{
        object_device_status_t ds;
        object_state_t st;

        if (!t->stop_requested || t->stop_confirmed)
                return;

        /*
         * 真机前整改：停止不是一次性事件。零命令未确认前，每个控制
         * 周期都重发 —— 首次派发失败、或设备短暂离线后恢复，都不能
         * 让上一条非零命令留在驱动器里。拒绝计入 rejected_cmds。
         */
        if (submit_cmd(t, now_ns, 0) != MOTION_OK)
                t->rejected_cmds++;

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

static void abort_task(kernel_task_t *t, kernel_task_fault_t fault,
                       u64 now_ns)
{
        if (t->fault != KERNEL_TASK_FAULT_NONE)
                return;
        t->fault = fault;
        t->settle = 0;
        request_stop(t, now_ns);
        update_stop(t, now_ns);   /* 立即派发零命令，不留非零命令在驱动器 */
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
        if (t->cancelled) {
                /* 评审 P2-3：取消只走停止确认路径，绝不报告 done。 */
                update_stop(t, now_ns);
                return true;
        }
        if (t->done) {
                update_stop(t, now_ns);
                return true;
        }
        if (!object_state(t->wire, &st))
                return true;

        /*
         * 评审 P1：行程限位在运动全程持续生效。实测位置越过自述
         * 限位即本地中止 —— 目标合法不代表外力或超调不会越限。
         */
        if (t->has_limits &&
            (st.position[0] < t->limit_min || st.position[0] > t->limit_max)) {
                abort_task(t, KERNEL_TASK_FAULT_LIMIT, now_ns);
                return true;
        }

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
                /*
                 * 评审 P1：done 必须同时满足「到位保持」与「停止确认」。
                 * 设备模式需要停止请求之后的新鲜零速采样；无设备模型
                 * 以零命令被接受为确认。只数周期会在设备尚未确认停止
                 * 时就向外报告完成。
                 */
                t->target_reached = true;
                request_stop(t, now_ns);
                update_stop(t, now_ns);   /* 零命令重发 + 停止确认检查 */
                t->settle++;
                if (t->settle >= 2 && t->stop_confirmed)
                        t->done = true;
                return true;
        }

        t->settle = 0;
        rate = err > 0 ? t->max_rate : -t->max_rate;
        if (submit_cmd(t, now_ns, rate) != MOTION_OK)
                t->rejected_cmds++;
        return true;
}

bool kernel_task_done(const kernel_task_t *t)
{
        return t != NULL && t->done;
}

bool kernel_task_target_reached(const kernel_task_t *t)
{
        return t != NULL && t->target_reached;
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

/*
 * 评审 P2-3：显式取消。发出停止请求并置 cancelled（幂等：无活动
 * 任务时返回 false，状态不变）；取消的任务绝不报告 done。
 */
bool kernel_task_cancel(kernel_task_t *t, u64 now_ns)
{
        if (t == NULL || t->wire == WIRE_NONE || t->done ||
            t->fault != KERNEL_TASK_FAULT_NONE || t->cancelled)
                return false;
        t->cancelled = true;
        request_stop(t, now_ns);
        update_stop(t, now_ns);   /* 立即派发零命令 */
        return true;
}

/*
 * 真机前整改：active = 轴仍被本任务占用。任务从受理起持有轴，
 * 直到停止被确认后才释放 —— done、或（取消/故障且停止已确认）。
 * 未确认停止的取消/故障任务继续占用：上一条命令可能还在驱动器里，
 * 此刻接受新任务就是在未证明静止的轴上重新通电。设备离线导致的
 * 永久未确认会一直占用该轴（直到重启），这是如实的安全姿态。
 */
bool kernel_task_active(const kernel_task_t *t)
{
        if (t == NULL || t->wire == WIRE_NONE || t->done)
                return false;
        if (t->cancelled || t->fault != KERNEL_TASK_FAULT_NONE)
                return !t->stop_confirmed;
        return true;
}

bool kernel_task_cancelled(const kernel_task_t *t)
{
        return t != NULL && t->cancelled;
}