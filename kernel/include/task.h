/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kernel/task.h — R3 位置任务引擎（执行服务自治，产品机制）
 *
 * 这是「神经在无信息情况下继续预计好工作」的最小可证载体：
 * 大脑只给一次目标，此后不需要任何脑部输入——执行服务每个周期
 * 读回实测位置，向目标收敛，到位后发静止并按停止确认保持。
 *
 * 本文件编入发布镜像（评审后从自检专用列表拆出）；主循环的接入
 * 不带 DONOS_SELFTEST 条件。当前只接一根轴、一条命令面
 * （base_apply），不涉及多任务队列、能力或端点 IPC —— 属于
 * C-04/IPC 阶段。
 */
#ifndef DONOS_KERNEL_TASK_H
#define DONOS_KERNEL_TASK_H

#include "../../base/include/base.h"
#include "../../base/include/object.h"

typedef enum {
        KERNEL_TASK_FAULT_NONE = 0,
        KERNEL_TASK_FAULT_STALL,       /* 有反馈但位置长期不前进：堵转 */
        KERNEL_TASK_FAULT_FEEDBACK,    /* 编码器/反馈失效 */
        KERNEL_TASK_FAULT_TIMEOUT,     /* 整体执行超时 */
        KERNEL_TASK_FAULT_LIMIT        /* 目标越过自述行程限位 */
} kernel_task_fault_t;

typedef struct {
        wire_t       wire;          /* WIRE_NONE = 空闲 */
        u64          period_ns;     /* 任务执行周期（与物件周期一致） */
        motion_fixed_t target;      /* 目标位置，Q32.32 m */
        motion_fixed_t tolerance;   /* 到位容差，Q32.32 m */
        motion_fixed_t max_rate;    /* 最大速率，Q32.32 m/s */
        unsigned     settle;        /* 已连续到位多少个周期 */
        bool         done;          /* 到位保持且停止已确认（评审 P1 语义） */
        bool         target_reached;/* 位置误差已进入容差（与停止确认独立） */
        bool         cancelled;     /* 评审 P2-3：被 CANCEL 显式取消 */

        /* 评审 P1：自述行程限位（受理时捕获，运动全程连续检查）。 */
        bool           has_limits;
        motion_fixed_t limit_min;
        motion_fixed_t limit_max;
        u32            rejected_cmds; /* base_apply 拒绝的命令计数（诊断） */

        /* R4：可选本地保护配置；三项全零时保持 R3 行为。 */
        u64 task_timeout_ns;
        u64 stall_timeout_ns;
        u64 max_sample_age_ns;

        /* R4：运行证据与故障锁存。 */
        u64 started_at_ns;
        u64 last_progress_ns;
        motion_fixed_t last_position;
        bool have_position;
        kernel_task_fault_t fault;

        /* R4：停止请求与停止确认是两件不同的事。 */
        bool stop_requested;
        u64 stop_requested_at_ns;
        bool stop_confirmed;
        u64 stop_confirmed_at_ns;
        bool stop_unconfirmed;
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

/* 该轴是否已到达目标并保持停止。
 * done = 到位保持（连续容差周期）且停止已确认：设备模式要求停止
 * 请求之后的新鲜零速采样，无设备模型以零命令被接受为确认。 */
bool kernel_task_done(const kernel_task_t *t);

/* 位置误差已进入容差带（不依赖停止确认）。 */
bool kernel_task_target_reached(const kernel_task_t *t);

/* R4：开启本地保护；0 表示该项不限。可在 start 前或后调用。 */
bool kernel_task_set_safety(kernel_task_t *t, u64 task_timeout_ns,
                            u64 stall_timeout_ns, u64 max_sample_age_ns);

kernel_task_fault_t kernel_task_fault(const kernel_task_t *t);
bool kernel_task_aborted(const kernel_task_t *t);
bool kernel_task_stop_requested(const kernel_task_t *t);
bool kernel_task_stop_confirmed(const kernel_task_t *t);
bool kernel_task_stop_unconfirmed(const kernel_task_t *t);

/* 评审 P2-3：显式取消与活动判定。取消发出停止请求、置 cancelled；
 * 取消的任务绝不报告 done。真机前整改：active = 轴仍被本任务占用 ——
 * 任务持有轴直到停止被确认（done、或取消/故障且停止已确认）。
 * 未确认停止时新任务一律拒绝（kernel_task_start 与 brainlink 的
 * BUSY 同一语义）；设备离线导致的永久未确认会持续占用该轴。 */
bool kernel_task_cancel(kernel_task_t *t, u64 now_ns);
bool kernel_task_active(const kernel_task_t *t);
bool kernel_task_cancelled(const kernel_task_t *t);

#endif /* DONOS_KERNEL_TASK_H */