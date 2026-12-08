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

## 6. 当前实现状态与证据映射（截至本提交）

标记为“已有验证”的单元均可由 `make check-all` 重跑；“待实现”不得引用为已通过。

| 测试 ID | 状态 | 证据 |
|---|---|---|
| FM-DRIVER-REFUSE-01 | 已有验证 | tests/host/test_device.c::device refuse；E1+E2 |
| FM-DRIVER-TIMEOUT-01 | 待实现 | 需驱动请求/回复模型与 TIMEOUT 回执 |
| FM-DRIVER-LATE-REPLY-01 | 待实现 | 依赖请求序号/世代丢弃逻辑 |
| FM-DRIVER-RESTART-01 | 部分验证（换绑失效己覆盖：tests/host/test_audit.c::stop-confirmation；重启基线重建待实现） | E1+E2 |
| FM-ENCODER-LOSS-01 | 已有验证 | tests/host/test_device.c / test_wheel.c；E1+E2 |
| FM-POSE-INVALID-01 | 已有验证 | tests/host/test_audit.c::pose；E1+E2 |
| FM-FRAME-BROKEN-01 | 已有验证 | tests/host/test_device.c（断链抑制下发）；E1+E2 |
| FM-FRAME-CYCLE-01 | 已有验证 | tests/host/test_chains.c / base/verify（成环拒绝）；E1+E2 |
| FM-COMMAND-WINDOW-01 | 已有验证 | base/verify 自检：受理窗口语义；E1 |
| FM-TIMED-ZERO-REFUSED-01 | 已有验证 | tests/host/test_timed.c + tools/falsify-timed-motion.sh；E1+E2 |
| FM-TIMED-FEEDBACK-LOSS-01 | 已有验证 | tests/host/test_timed.c + falsify；E1+E2 |
| FM-TIMED-REPLACEMENT-01 | 已有验证 | tests/host/test_timed.c + tests/host/test_audit.c；E1+E2 |
| FM-BRAIN-REPLACEMENT-01 | 已有验证（宿主） | tests/host/test_handover.c + tools/falsify-p1-handover.sh；E1+E2 |
| FM-BRAIN-INSTALL-FAIL-01 | 已有验证（宿主） | tests/host/test_handover.c；E1+E2 |
| FM-BRAIN-EXIT-01 / FM-BRAIN-READONLY-01 / FM-BRAIN-REVOKE-01 / FM-BRAIN-CRASH-01 | 待实现 | 需要内核上下文、能力与用户态 |
| FM-IPC-FULL-01 / FM-IPC-POINTER-01 | 待实现 | 需要端点队列与受控 copy-in/out |
| FM-CONTEXT-RECYCLE-01 / FM-ADDRESS-SPACE-01 / FM-RESOURCE-LEAK-01 | 待实现 | 需要上下文、地址空间与资源回收 |
| FM-TIME-WRAP-01 | 部分验证（测试覆盖部分回绕路径） | tests/host/test_timed.c；完整回绕需 PR-02 定时器实现 |

ABI 结构与纯校验有自动化证据（`make check-abi`）；用户缓冲区隔离、权限与隔离属于运行时验收，须 PR-02 后在 QEMU 中证明。

## 7. 真实硬件补充

上述机制测试仍不能证明物理行为。真实台架必须另外覆盖正常运动、堵转、驱动拒绝、编码器掉线、断链、热插拔、定时停止、脑退出恢复、长时运行和停止延迟，记录硬件、固件提交、接线、参数与原始日志。未执行的台架项目保持未测状态。
