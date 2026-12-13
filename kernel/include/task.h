/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/task.h — R3 位置任务引擎（执行服务自治）
 *
 * 这是「神经在无信息情况下继续预计好工作」的最小可证载体：
 * 大脑只给一次目标，此后不需要任何脑部输入——执行服务每个周期
 * 读回实测位置，向目标收敛，到位后发静止并按容差保持。
 *
 * 本阶段（R3 自检）只接一根轴、一条命令面（base_apply），不涉及
 * 多任务队列、能力或端点 IPC —— 那些属于 C-04/IPC 阶段。
 */
#ifndef DONOS_KERNEL_TASK_H
#define DONOS_KERNEL_TASK_H

#include "../../base/include/base.h"
#include "../../base/include/object.h"

typedef struct {
        wire_t       wire;          /* WIRE_NONE = 空闲 */
        u64          period_ns;     /* 任务执行周期（与物件周期一致） */
        motion_fixed_t target;      /* 目标位置，Q32.32 m */
        motion_fixed_t tolerance;   /* 到位容差，Q32.32 m */
        motion_fixed_t max_rate;    /* 最大速率，Q32.32 m/s */
        unsigned     settle;        /* 已连续到位多少个周期 */
        bool         done;
} kernel_task_t;

void kernel_task_init(kernel_task_t *t);

/* 领取任务：单一活动任务，重复领取视为更新目标。失败返回 false。 */
bool kernel_task_start(kernel_task_t *t, wire_t wire, u64 period_ns,
                       motion_fixed_t target, motion_fixed_t tolerance,
                       motion_fixed_t max_rate);

/*
 * 执行一步（每次都应在主循环里、与 object_run 同步调用）。
 * 读到实测位置，算误差，发一条收敛速度命令；到位并持续保持后
 * 发静止并置 done。返回 false 表示任务无效（无物件等）。
 */
bool kernel_task_step(kernel_task_t *t, u64 now_ns);

/* 该轴是否已到达目标并保持停止。 */
bool kernel_task_done(const kernel_task_t *t);

#endif /* DONOS_KERNEL_TASK_H */