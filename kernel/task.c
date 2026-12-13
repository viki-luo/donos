/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/task.c — R3 位置任务引擎实现
 *
 * 任务：给定目标，驱动物件到目标后保持静止。全程不依赖大脑 ——
 * 大脑一次性提交目标后，每个周期由执行层独立推进，直到完成。
 *
 * 收敛律：bang-bang——误差为正给 +max_rate，为负给 -max_rate，
 * 进入容差带后停车并按周期计数保持。命令的新鲜度窗口只有两个
 * 周期：执行层每个周期都会续发；大脑消失后引擎仍然继续，
 * 窗口过期只会让陈旧命令失效，不会让任务中断。
 */
#include "task.h"

#include <stddef.h>

static motion_fixed_t absfx(motion_fixed_t v)
{
        return v < 0 ? -v : v;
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
}

bool kernel_task_start(kernel_task_t *t, wire_t wire, u64 period_ns,
                       motion_fixed_t target, motion_fixed_t tolerance,
                       motion_fixed_t max_rate)
{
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
        return true;
}

static void submit_cmd(kernel_task_t *t, u64 now_ns, motion_fixed_t rate)
{
        motion_event_t ev;

        ev.wire = t->wire;
        ev.frame = FRAME_WORLD;
        ev.issued_at_ns = now_ns;
        ev.duration_ns = 2 * t->period_ns;   /* 新鲜度窗口 */
        ev.dof = 1;
        ev.motion[0] = rate;
        base_apply(now_ns, &ev);              /* 基座无权异议命令本身 */
}

bool kernel_task_step(kernel_task_t *t, u64 now_ns)
{
        object_state_t st;
        motion_fixed_t err, rate;

        if (t == NULL || t->wire == WIRE_NONE)
                return false;
        if (t->done)
                return true;
        if (!object_state(t->wire, &st))
                return true;    /* 暂缺反馈：保持不动，等下一步 */

        err = t->target - st.position[0];

        if (absfx(err) <= t->tolerance) {
                /* 到位：发零命令并计数，连续 2 个周期即判完成。 */
                submit_cmd(t, now_ns, 0);
                t->settle++;
                if (t->settle >= 2)
                        t->done = true;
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