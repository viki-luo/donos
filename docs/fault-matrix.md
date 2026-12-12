# DONos 故障与证据矩阵

本矩阵规定故障的发现、报告、恢复及禁止结论。测试 ID 是后续实现的稳定引用；**当前未实现的测试不得写成已通过**。

证据等级：E1 = 可复查实测日志；E2 = 自动化门禁，且能用变异体使其失败；E3 = 仅代码或设计论证。QEMU 不是实际硬件，宿主假驱动不是物理设备。

## 1. 大脑与权限

| 测试 ID | 场景 | 必须观察 | 禁止结论 | 最低证据 |
|---|---|---|---|---|
| FM-BRAIN-EXIT-01 | 大脑命令物件运动后异常退出 | 未来 IPC 权限被撤销，物件继续既定命令 | 大脑退出等于物件停止 | E1+E2 |
| FM-BRAIN-READONLY-01 | 仅有READ的主体提交运动 | 返回E_PERMISSION，读取仍可用 | 只读等于可写 | E1+E2 |
| FM-BRAIN-REVOKE-01 | 撤销原本拥有的 `APPLY` 能力 | 后续运动命令返回 `E_PERMISSION`，读取仍可用 | 有效接线等于通用权限 | E1+E2 |
| FM-BRAIN-REPLACEMENT-01 | 新大脑接管正在运动的物件 | 新大脑读取现场，首拍只排期，不重复积分 | 从旧大脑迁移状态 | E1+E2 |
| FM-BRAIN-INSTALL-FAIL-01 | 新控制器参数或参照系无效 | 安装失败，旧控制器和物件现场保留 | 失败安装可以卸掉旧控制器 | E1+E2 |
| FM-BRAIN-CRASH-01 | 用户大脑访问非法地址 | 用户上下文受控退出，内核和其他物件继续运行 | 用户错误可破坏内核 | E1+E2 |

## 2. 驱动与反馈

| 测试 ID | 场景 | 必须观察 | 禁止结论 | 最低证据 |
|---|---|---|---|---|
| FM-DRIVER-REFUSE-01 | `set_velocity` 返回失败 | 回执 `FAILED`，监视器区分下发失败与运动偏差 | 驱动拒绝等于堵转或停止 | E1+E2 |
| FM-DRIVER-TIMEOUT-01 | 驱动永不回复 | 报告 `TIMEOUT`，主运动环仍可推进其他物件 | 超时等于零速被接受或已停止 | E1+E2 |
| FM-DRIVER-LATE-REPLY-01 | 超时后收到旧请求回复 | 按序号/设备世代丢弃迟到回复 | 迟到回复可作为当前命令结果 | E1+E2 |
| FM-DRIVER-RESTART-01 | 驱动退出并重启 | 反馈与定时任务失效，重新建立采样基准 | 继承旧反馈或旧停止确认 | E1+E2 |
| FM-ENCODER-LOSS-01 | 驱动在线但编码器失败 | 保留历史值，反馈不新鲜，停止闭环纠偏 | 历史值是当前零速度 | E1+E2 |
| FM-POSE-INVALID-01 | 设备上报非单位四元数 | 整次采样失败，保留旧值与成功时间 | 非法姿态可参与旋转解算 | E1+E2 |

## 3. 参照系与运动语义

| 测试 ID | 场景 | 必须观察 | 禁止结论 | 最低证据 |
|---|---|---|---|---|
| FM-FRAME-BROKEN-01 | 直接父物件在线但祖先离开 | 抑制旧参照下发，继续独立采样 | 旧世界坐标仍正确 | E1+E2 |
| FM-FRAME-CYCLE-01 | 参照链成环 | 报告成环，不重复遍历或积分 | 成环只是“链太深” | E1+E2 |
| FM-COMMAND-WINDOW-01 | 事件在窗口内受理，窗口之后运行 | 受理后运动继续，直到新命令或本地任务策略 | 窗口到期自动停止 | E1+E2 |
| FM-TIMED-ZERO-REFUSED-01 | 定时任务到期但驱动拒绝零速 | 记录零速请求及失败，继续报告未确认 | 驱动拒绝等于已停止 | E1+E2 |
| FM-TIMED-FEEDBACK-LOSS-01 | 零速被接受但反馈随后丢失 | 停止确认暂停，恢复后重新累计保持时间 | 历史零反馈可确认停止 | E1+E2 |
| FM-TIMED-REPLACEMENT-01 | 新命令或新设备替换旧任务 | 旧任务中断，不能影响新命令或设备 | 旧截止时间可控制新任务 | E1+E2 |

## 4. 内核机制与资源生命周期

| 测试 ID | 场景 | 必须观察 | 禁止结论 | 最低证据 |
|---|---|---|---|---|
| FM-IPC-FULL-01 | 端点队列达到容量 | 返回 `E_AGAIN`，旧消息不丢失，序号不推进 | 队满可以覆盖旧消息 | E1+E2 |
| FM-IPC-POINTER-01 | 用户传内核地址或未映射地址 | 系统调用拒绝，内核继续运行 | 用户指针可直接解引用 | E1+E2 |
| FM-CONTEXT-RECYCLE-01 | 上下文退出后创建新上下文 | 旧上下文/端点句柄仍失效 | 旧引用可命中新上下文 | E1+E2 |
| FM-ADDRESS-SPACE-01 | 用户尝试读写其他地址空间 | 页错误被受控处理，目标空间不变 | 用户页表可任意访问内核 | E1+E2 |
| FM-TIME-WRAP-01 | 时间接近比较回绕点 | 无提前唤醒、永久睡眠或负反馈年龄 | 回绕可被当成时间回退 | E1+E2 |
| FM-RESOURCE-LEAK-01 | 反复创建/退出大脑与驱动 | 页表、栈、端点、能力均回收，容量可复用 | 只退出不回收也可长期使用 | E1+E2 |

## 5. 变异体要求

每类机制至少有一个可拒绝实现的变异体：

- 跳过权限检查或能力撤销。
- 让旧上下文世代直接复用。
- 允许用户页访问内核页或执行数据页。
- 队满覆盖消息、唤醒后重复消费。
- 把超时当接受、把驱动拒绝当停止。
- 接受迟到回复或继承旧反馈。
- 时间回绕时直接比较而不使用约定算法。

变异体崩溃、段错误或断言失败都可作为“缺陷被拒绝”的证据，但正常实现必须完整通过。不得删除失败断言后宣称通过。

## 6. 实现状态、责任分工与证据映射（截至本提交）

状态分四档：`已有验证`（可由 `make check-all` 重跑且断言已逐条核对）、`部分验证`（已有断言覆盖一部分场景）、`待实现`、`需硬件`。证据分级沿用开头定义；**E2 只在存在已提交的变异脚本时标注**。本表所有断言名均已在源码中核对；此前的悬空引用（`tests/host/test_chains.c`，不存在）已改为真实位置。

### 6.1 状态与证据

| 测试 ID | 状态 | 当前证据 | 目标证据 | 运行方式与关键断言 |
|---|---|---|---|---|
| FM-DRIVER-REFUSE-01 | 已有验证 | E1（宿主） | E1+E2 | `make host-test`：test_device.c「driver failure is visible while feedback still succeeds」「the monitor distinguishes driver failure from feedback loss」 |
| FM-DRIVER-TIMEOUT-01 | 待实现 | 无 | E1+E2 | 计划：驱动请求/回复模型与 `TIMEOUT` 回执（C-05） |
| FM-DRIVER-LATE-REPLY-01 | 待实现 | 无 | E1+E2 | 计划：按请求序号/设备世代丢弃迟到回复（C-05） |
| FM-DRIVER-RESTART-01 | 部分验证 | E1+E2（更换路径） | E1+E2（重启路径） | 已覆盖：test_device.c「replacing a device clears feedback and receipts」「a reused slot does not inherit the previous device」+ test_audit.c「the old stop confirmation does not survive the device change」+ 变异 `stop-timestamp-kept`；待实现：驱动进程重启后的采样基准重建 |
| FM-ENCODER-LOSS-01 | 已有验证 | E1（宿主） | E1+E2 | `make host-test`：test_device.c「failed feedback retains its timestamp but is not fresh」「missing feedback is not reported as current drift」「a failed sample keeps the last measured value」 |
| FM-POSE-INVALID-01 | 已有验证 | E1+E2 | E1+E2 | `make check-audit-fixes`：test_audit.c「a non-unit pose is not accepted as feedback」+ 变异 `pose-unvalidated` |
| FM-FRAME-BROKEN-01 | 已有验证 | E1+E2 | E1+E2 | test_device.c「a broken ancestor suppresses stale device commands」「blocked dispatch is distinct from driver failure」+ 变异 `broken-frame-continues`（falsify-timed-motion.sh） |
| FM-FRAME-CYCLE-01 | 已有验证 | E1（目标+宿主） | E1+E2 | 目标自检 base/verify.c「a two-object cycle reports CYCLE」；宿主 monitor/monitor_verify.c「a cycle is reported as RESOLVE, not silently ignored」；变异脚本待补 |
| FM-COMMAND-WINDOW-01 | 已有验证 | E1（目标+宿主） | E1+E2 | 目标自检 base/verify.c「R2 the object keeps stepping after the window has passed」「an event exactly at its deadline is still accepted」「an event issued in the future is rejected」「a zero-length window is rejected」「a window that wraps the clock counter is rejected」；宿主 test_abi.c 结构层同语义；窗口对象级变异待补 |
| FM-TIMED-ZERO-REFUSED-01 | 已有验证 | E1+E2 | E1+E2 | `make check-timed-motion`：test_timed.c「driver refusal of zero is not reported as accepted or stopped」+ 变异 `accept-failed-zero` |
| FM-TIMED-FEEDBACK-LOSS-01 | 已有验证 | E1+E2 | E1+E2 | test_timed.c「a failed sample resets the quiet hold」「the full hold must elapse again after recovery」+ 变异 `stale-feedback-stop` |
| FM-TIMED-REPLACEMENT-01 | 已有验证 | E1+E2 | E1+E2 | test_timed.c「a new command interrupts the old task before dispatch」「replacing the device interrupts the active task」「the old deadline cannot zero the replacement command」+ 变异 `inherited-device-task`、`replacement-without-interrupt` |
| FM-BRAIN-REPLACEMENT-01 | 部分验证 | E1（宿主）+E2（安装失败路径） | E1+E2（含首拍不重复积分的变异） | `make check-all`（handover 变异）：test_handover.c「the new controller's first cycle sends nothing」「the swap itself does not touch the object」+ 变异 `uninstall-on-failure`；「不重复积分」的专项变异待补 |
| FM-BRAIN-INSTALL-FAIL-01 | 已有验证 | E1+E2 | E1+E2 | test_handover.c「an invalid install is refused」「the previous controller survived the failed install」「a failed framed install preserves every controller field」+ 变异 `uninstall-on-failure` |
| FM-BRAIN-EXIT-01 | 待实现 | 无 | E1+E2 | 计划：内核上下文生命周期（C-01/C-02/C-04） |
| FM-BRAIN-READONLY-01 | 待实现 | 无 | E1+E2 | 计划：能力权限层（C-04） |
| FM-BRAIN-REVOKE-01 | 待实现 | 无 | E1+E2 | 计划：能力撤销（C-04） |
| FM-BRAIN-CRASH-01 | 已有验证（E1） | E1（双架构 QEMU） | E1+E2 | C-02：kernel_verify.c「a user syscall E_NOSYS arrives back as exit status -9」「faulting user context was terminated」「boot context kept running after the user fault」；E2 与变异脚本待补 |
| FM-IPC-FULL-01 | 待实现 | 无 | E1+E2 | 计划：端点队列与背压（C-04 后的 IPC 阶段） |
| FM-IPC-POINTER-01 | 待实现 | 无 | E1+E2 | 计划：受控 copy-in/out 与用户指针校验；当前无指针型系统调用落地，暂不实现 |
| FM-CONTEXT-RECYCLE-01 | 已有验证（E1） | E1（双架构 QEMU） | E1+E2 | `make check`：kernel_verify.c「a reused slot gets a fresh handle」「the old handle a is still dead after reuse」「a dead context cannot be switched to again」；世代耗尽退休路径与变异脚本待补 |
| FM-ADDRESS-SPACE-01 | 已有验证（E1） | E1（双架构 QEMU） | E1+E2 | C-02：每用户上下文私有页表（x86_64 四级复制内核映射；riscv64 Sv39 root[2]/root[0] 分离）+「a user page fault kills only that context」「a user write to its own code page is a page fault」；跨上下文互窥的专项探针与 E2 待补 |
| FM-RESOURCE-LEAK-01 | 待实现 | 无 | E1+E2 | 计划：资源回收（C-02/C-03） |
| FM-TIME-WRAP-01 | 部分验证 | E1+E2（事件窗口回绕、任务时间回退） | E1+E2（等待/唤醒回绕） | 已覆盖：base/verify.c「a window that wraps the clock counter is rejected」+ test_timed.c「time rollback leaves the timed state untouched」+ 变异 `wrapped-deadline`；待实现：端点等待与定时器唤醒的回绕路径（C-03） |

ABI 结构与纯校验的自动化证据见 `make check-abi`（布局探针、27 项结构断言、三个变异）。**这些只证明布局与纯函数校验**；用户缓冲区隔离、权限、排队与寄存器保存是运行时验收，属于 C-01/C-02 及后续阶段的 QEMU 证据，不在本提交宣称。

### 6.2 责任分工：发现 / 报告 / 恢复

「恢复」指决定后续动作的责任方，不是系统自动恢复的承诺；未实现层标注计划归属。

| 测试 ID | 发现者 | 报告者 | 恢复责任方 |
|---|---|---|---|
| FM-DRIVER-REFUSE-01 | 物件（设备回执） | `object_device_status()`、监视器 `MON_E_DISPATCH` | 大脑（读回执后决策）；无大脑时按预配置本地策略 |
| FM-DRIVER-TIMEOUT-01 | 计划：请求管理机制 | 计划：`TIMEOUT` 回执 | 计划：大脑或本地保护；不得由超时推断物理停止 |
| FM-DRIVER-LATE-REPLY-01 | 计划：请求序号比对 | 计划：丢弃计数/事件 | 计划：请求管理机制忽略迟到回复 |
| FM-DRIVER-RESTART-01 | 物件（设备失效路径） | 采样失败回执、`FEEDBACK` 事件 | 大脑或本地保护；反馈基准由重新采样建立 |
| FM-ENCODER-LOSS-01 | 物件（采样失败记录） | `object_feedback_fresh()`=false、监视器 | 大脑停止闭环纠偏；物件保留历史值不伪造零速 |
| FM-POSE-INVALID-01 | 物件（单位四元数校验） | 整次采样 `FAILED` | 大脑或本地保护；物件保留上一份实测 |
| FM-FRAME-BROKEN-01 | 物件（参照链校验） | `BLOCKED_FRAME` 回执、监视器 `MON_E_RESOLVE` | 执行层抑制旧参照下发；大脑显式改参照后恢复 |
| FM-FRAME-CYCLE-01 | 物件（解算遍历记录） | `OBJECT_RESOLVE_CYCLE`、监视器 | 大脑修复参照配置；物件拒绝解算、位置保持 |
| FM-COMMAND-WINDOW-01 | 物件（受理时刻校验） | `MOTION_E_DEADLINE`/窗口拒绝 | 大脑在窗口内重新提交；已受理命令不回滚 |
| FM-TIMED-ZERO-REFUSED-01 | 物件（定时任务到期路径） | 零速请求与失败分别记录 | 大脑或本地保护；停止确认保持未确认 |
| FM-TIMED-FEEDBACK-LOSS-01 | 物件（保持计时中断） | 停止确认暂停、监视器 | 物件重置保持计时；恢复后重新累计 |
| FM-TIMED-REPLACEMENT-01 | 物件（任务绑定校验） | `OBJECT_TIMED_E_REPLACED`/`E_DEVICE` | 物件中断旧任务；新命令/新设备绑定新任务 |
| FM-BRAIN-REPLACEMENT-01 | 控制层（安装校验） | 安装结果与首拍行为 | 新大脑读取现场；物件状态不被触碰 |
| FM-BRAIN-INSTALL-FAIL-01 | 控制层（本地候选初始化） | 安装失败返回值 | 控制层保留原控制器；物件继续受原控制 |
| FM-BRAIN-EXIT-01 | 计划：上下文生命周期 | 计划：退出事件 | 计划：内核撤销未来 IPC 权限；执行服务保留既定任务 |
| FM-BRAIN-READONLY-01 | 计划：能力权限层 | 计划：`E_PERMISSION` | 计划：大脑申请授权；物件侧不受影响 |
| FM-BRAIN-REVOKE-01 | 计划：能力权限层 | 计划：`E_PERMISSION` | 计划：授权方重新授予；已受理运动不回滚 |
| FM-BRAIN-CRASH-01 | 计划：页错误/异常处理 | 计划：受控退出事件 | 计划：内核回收该上下文；其他上下文与执行服务继续 |
| FM-IPC-FULL-01 | 计划：端点队列 | 计划：`E_AGAIN` | 计划：发送方重试或放弃；物件命令序号不推进 |
| FM-IPC-POINTER-01 | 计划：copy-in 校验 | 计划：`E_INVAL` | 计划：调用者修正缓冲区；内核逻辑不提交 |
| FM-CONTEXT-RECYCLE-01 | 上下文表（句柄世代查找） | `kernel_ctx_switch` 返回 false、`kernel_ctx_alive` 返回 false | 调用者重新创建上下文；旧句柄永久失效 |
| FM-ADDRESS-SPACE-01 | 计划：页错误处理 | 计划：受控页故障事件 | 计划：内核终止故障上下文；目标空间不变 |
| FM-RESOURCE-LEAK-01 | 计划：资源回收路径 | 计划：回收统计 | 计划：内核在退出路径统一回收 |
| FM-TIME-WRAP-01 | 各层（溢出检查） | `E_OVERFLOW`/受控故障 | 调用者按错误处理；不得把回绕当时间回退 |

## 7. 真实硬件补充

上述机制测试仍不能证明物理行为。真实台架必须另外覆盖正常运动、堵转、驱动拒绝、编码器掉线、断链、热插拔、定时停止、脑退出恢复、长时运行和停止延迟，记录硬件、固件提交、接线、参数与原始日志。未执行的台架项目保持未测状态。
