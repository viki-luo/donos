/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * handover.c — 换命令来源，不搬状态
 */
#include "handover.h"

const char *control_kind_name(control_kind_t kind)
{
        switch (kind) {
        case CONTROL_NONE:     return "none";
        case CONTROL_SPEED:    return "speed-loop";
        case CONTROL_POSITION: return "position-loop";
        }

        return "unknown";
}

bool control_install(control_source_t *cs, control_kind_t kind, wire_t w,
                     u64 period_ns, motion_fixed_t target,
                     motion_fixed_t gain, motion_fixed_t limit)
{
        return control_install_framed(cs, kind, w, FRAME_WORLD, period_ns,
                                     target, gain, limit);
}

bool control_install_framed(control_source_t *cs, control_kind_t kind, wire_t w,
                            wire_t frame, u64 period_ns, motion_fixed_t target,
                            motion_fixed_t gain, motion_fixed_t limit)
{
        control_loop_t fresh;

        if (cs == 0 || kind == CONTROL_NONE)
                return false;

        /*
         * 全部候选参数先在**局部**变量里建好并校验，最后一次性提交。
         *
         * 早先先调用 control_install() 覆盖旧控制器，再校验参照系；
         * 参照系无效时只能 control_uninstall() —— 于是一次失败的安装
         * 把原本好好的控制器也卸掉了，与「安装失败保留旧控制器」的承诺相反。
         * 现在任何一步失败都不会触碰 cs。
         */
        bool ok = false;

        if (kind == CONTROL_SPEED)
                ok = wheel_control_init(&fresh, w, period_ns, target, gain, limit);
        else if (kind == CONTROL_POSITION)
                ok = joint_control_init(&fresh, w, period_ns, target, gain, limit);

        if (!ok)
                return false;

        /* 参照系在候选对象上设置并校验；FRAME_WORLD 恒有效 */
        if (!control_set_frame(&fresh, frame))
                return false;

        /* 提交点：此刻起才是新控制器 */
        cs->kind = kind;
        cs->loop = fresh;
        cs->installs++;

        /*
         * 刻意不读旧 loop 的任何字段：这里是「换来源」，
         * 不是「交接」。物件自己的实测就是新控制器唯一的初始信息。
         */
        return true;
}

void control_uninstall(control_source_t *cs)
{
        if (cs == 0)
                return;

        cs->kind = CONTROL_NONE;
        cs->loop.commands_sent = 0;
        cs->loop.refusals = 0;
        cs->loop.last_run_ns = 0;
}

bool control_step(control_source_t *cs, u64 now_ns)
{
        if (cs == 0)
                return false;

        switch (cs->kind) {
        case CONTROL_SPEED:
                return wheel_control_step(&cs->loop, now_ns);
        case CONTROL_POSITION:
                return joint_control_step(&cs->loop, now_ns);
        case CONTROL_NONE:
                return false;
        }

        return false;
}
