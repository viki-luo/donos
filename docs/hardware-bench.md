# 真实硬件台架验收协议

本协议用于完成软件测试不能替代的硬件验收。当前没有随仓库附带真实电机、编码器或台架日志，因此本文件是**待执行流程**，不是已完成验收的证明。

## 1. 最低台架

- 一台带独立编码器的轮子或关节。
- 与 DONos 运动接口连接的真实驱动器。
- 可分别制造驱动拒绝、编码器断线、参照物件拔除的测试手段。
- 单调时钟，以及与命令/采样共用的时间轴。
- 急停、供电限流和机械防护；首次测试必须有人值守。

不得以命令值代替编码器实测。驱动接受命令不等于物件已经运动，零速被接受也不等于物理静止。

## 2. 日志格式

每个执行机会输出一行 JSON。速度、位置使用 Q32.32 整数值，时间使用纳秒整数；所有记录共享同一单调时间轴。

必需字段：

```text
timestamp_ns, command_sequence,
command_linear_q, command_angular_q,
dispatch_result, dispatch_at_ns,
sample_result, sample_attempt_at_ns, sample_success_at_ns,
measured_linear_q, measured_angular_q, measured_position_q,
frame_wire, feedback_age_ns
```

`dispatch_result`：`pending / accepted / failed / blocked_frame / no_callback / blocked_timed`。

`sample_result`：`untried / ok / failed / no_callback`。

定时运动另记：

```text
timed_state, requested_at_ns, started_at_ns, deadline_ns,
expired_at_ns, zero_requested_at_ns, zero_accepted_at_ns,
stop_since_ns, confirmed_stop_at_ns, stop_max_sample_age_ns
```

停止确认必须满足：零速请求已发出、驱动已接受零速、独立反馈在允许年龄内持续满足停止阈值。日志校验失败时不得以人工编辑结果代替修复。

## 3. 场景与通过条件

| 场景 | 操作 | 必须观察到的结果 |
|---|---|---|
| 正常运动 | 正、反方向各运行一段已知时间 | 编码器位置独立变化，命令和实测不混同 |
| 堵转 | 在防护条件下限制机械运动 | 驱动可接受命令，但监视器识别命令/实测偏差 |
| 驱动拒绝 | 令 `set_velocity` 返回失败 | `FAILED` 与 `MON_E_DISPATCH`，不得误报堵转或停止 |
| 编码器掉线 | 保持驱动在线，断开反馈 | 保留历史值但反馈失效，报 `MON_E_FEEDBACK`，停止纠偏 |
| 断链 | 保持直接父物件在线，拔除祖先参照物 | 阻断旧参照命令，继续独立采样，报参照链故障 |
| 热插拔 | 更换设备并复用接线槽位 | 新设备不继承旧反馈有效性或旧定时任务 |
| 定时停止 | 运行定时任务至到期 | 分别记录到期、零速请求、驱动接受、反馈确认停止及延迟 |

结构校验命令：

```sh
python3 tools/bench_log.py bench.jsonl --expect driver-refusal
python3 tools/bench_log.py bench.jsonl --expect feedback-loss
python3 tools/bench_log.py bench.jsonl --expect broken-frame
python3 tools/bench_log.py bench.jsonl --expect confirmed-stop
```

校验器只检查日志结构和指定场景是否出现。正常运动、堵转、热插拔、测量精度与停止延迟必须由台架记录和人工复核，不能由 `--expect` 推断。

## 4. 耐久性与停止延迟

- 先完成 1 小时连续运行，再完成 8 小时连续运行。
- 热插拔至少 1000 次，命令切换至少 100000 次，反馈和驱动故障恢复各至少 1000 次。
- 检查句柄不复活、命令序号不回绕、反馈时间不倒退、任务不跨设备继承、内存不增长、异常均被报告。
- 定时停止至少覆盖正常停止、零速被拒、反馈中断后恢复、漏拍和新任务替换。
- 报告“到期→零速请求”“零速请求→驱动接受”“驱动接受→反馈确认停止”的 p50/p99/max，单位必须来自真实台架时钟。

宿主浸泡测试 `build/host/test_soak.exe` 已覆盖 200000 次命令切换和 4000 次热插拔，但它不是上述真机时数的替代品。

## 5. 发布门槛

只有实际日志、硬件型号、固件提交、接线/参数、工况、异常与结果均可复查，才能写“指定硬件在指定工况下通过台架验收”。不得写成“所有硬件可用”或“已具备无人值守安全性”。未执行的项目保持未测状态。
