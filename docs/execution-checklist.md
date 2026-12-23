# DONos 可执行路线清单

> 这是一份可持续更新的工程清单。每完成一个条目，必须填写提交号、验证命令/CI run、结果和剩余风险；没有证据不得把 `~` 改成 `x`。
>
> 最后更新：2026-12-23  
> 当前基线：`99cdbe6`  
> 当前状态：QEMU 软件路线双架构 CI 绿（Build run 51270920786 / QEMU run 51270921004，零注解）；C-04 第二阶段全部回归闭合（C-04c/d/e/f，`be2cee1`）；真机路线冻结。

## 状态标记

- `[ ]` 未开始
- `[~]` 进行中或有本地结果但未过完整门禁
- `[x]` 完成，已提交并有双架构/对应门禁证据
- `[!]` 阻塞或风险项，不能伪装成完成
- `—` 明确不在当前阶段

## 更新规则

每次修改本清单时，在“变更日志”追加一行：

```text
日期 | 条目 | 状态变化 | commit | 验证证据 | 剩余风险
```

完成条目的最小证据：

1. 工作树干净，或明确列出未提交文件；
2. 相关本地构建/回归结果；
3. 必要时双架构 QEMU 结果；
4. 相关 GitHub Actions run 结论；
5. 文档与实现的数值、错误码、边界一致。

---

# 0. 当前基线与已完成能力

## 0.1 软件路线基线

- [x] R1/R2/R3/R4：中断恢复、陷入栈、页表根、用户入口清零、上下文生命周期、看门狗、时间片抢占、位置任务、自持链路、故障反馈与停止确认。
- [x] P1：任务受理事务化、到位保持 + 停止确认才算 done、越限连续检查、STATUS 载荷更新。
- [x] P2-1：BrainLink 发布链路、双架构发布镜像验收、`wait=on` 串口配置。
- [x] P2-2：READY + PREEMPTABLE 轮转、真实 `sys_yield`、双上下文 A→B→A→B 回归。
- [x] P2-3：寄存器级让出回归、忙碌拒绝、显式取消、STATUS cancelled 位、去重窗口语义。
- [x] 真机前整改：停止持续重发、轴持有、离线永久未确认、设备模型回归。
- [x] C1 台架准备：BOARD 参数化、D1 编译/链接存根、UART 几何参数、板卡事实表。
- [x] 纯软件项 1：定时器抢占寄存器级回归（`8f41b75`）。
- [x] 纯软件项 2：宿主端 CANCEL 阶段按纪律撤下；内核取消自检保留（`40c4b3c`）。
- [x] 纯软件项 3：RFLAGS/sstatus 特权位核查（`36d84dd`）。
- [x] 纯软件项 4：C-04 最小端点机制（`a732cd2`、`b2b4a27`）。
- [x] C-04 评审修复：输入缓冲不变性、公共 ABI 队列上限统一为 16、8 字节指针对齐、死世代返回 E_DEAD、C-04b 端点边界回归（`c6e88cf`）。
- [x] C-04 第二阶段：WAITING park/wake 阻塞 wait——状态与等待记录、消息优先于到期、copyout 失败不消费、park/wake 寄存器槽语义、C-04c/C-04d 探针（`130f9dc`）。

## 0.2 当前门禁证据

- [x] HEAD `99cdbe6` 工作树干净。
- [x] GitHub Build workflow run 51270920786：success。
- [x] GitHub QEMU self-test workflow run 51270921004：success，零注解（full-gate 含 check-slim 发布镜像与自检尺寸门禁）。
- [x] 本地双架构 QEMU：C-04c timeout→E_TIMEOUT、C-04d send 唤醒→0、C-04e 两 waiter 只唤醒一个、C-04f 端点消失→E_DEAD，全 `kernel failures = 0`。
- [x] 尺寸预算：按实测值 + 余量记录在 `tools/size.sh`（release x86 load 256 KiB，CI 实测 258,068；selftest x86 412 KiB / rv 330 KiB，本地 clang 23 实测 413,716 / 334,008）。

## 0.3 当前已知限制

- [!] 真机尚未开始；D1 仅有编译/链接存根，不代表可运行板卡支持。
- [!] 物理 UART 时序、复位、断线、重连未验证。
- [!] 宿主端 CANCEL 在 icount 下三次失败后撤下；取消语义仅由内核自检确定性覆盖。
- [!] QEMU 对 CPL3 `popfq` 设置 IOPL 静默屏蔽而不是硬件预期的 #GP；已移入真机核查清单。
- [!] C-04 首版只有 4 个端点槽、每端点 16 条 FIFO；跨上下文权限、capability 撤销尚未实现；同一端点上两个 waiter 的并发等待与真实撤销 API 属第 3 优先级 capability 阶段（2.3 已按当前权限模型闭合）。

---

# 1. 第一优先级：稳定内核时间与内存访问边界

> 依赖：无。建议在 C-04 第二阶段之前完成。原因是 endpoint timeout 和未来 capability syscall 都依赖这些基础语义。

## 1.1 独立内核单调时钟

- [x] 新增 `kernel_now_ns()`，来源是架构单调时钟，不依赖 `object_run()` 或 `object_now_ns()`。
  - x86：PIT 100Hz tick × 10ms（TSC 暂无校准值，不伪装成纳秒）；
  - riscv64：time CSR（10MHz）换算纳秒；
  - 架构层对乘法溢出饱和到 `UINT64_MAX`，`sys_time_read` 再按 ABI 返回 E_OVERFLOW。
- [x] 时间用途映射：`sys_time_read` → `kernel_now_ns()`；物件周期推进/反馈年龄继续使用 `object_now_ns()`。endpoint timeout、scheduler/watchdog 尚未切换，列入后续条目。
- [x] 双架构回归：`kernel clock is monotonic`、`kernel clock is independent of object clock`；riscv64 373 项 / x86_64 391 项，全 `kernel failures = 0`。
- [x] 更新 `docs/syscall-abi.md/.en.md`，明确 syscall 内核时钟与 object execution clock 分离；`docs/design.md/.en.md` 的时间源扩展留待后续调度语义阶段。

**验收证据**：本地双架构 QEMU 自检全绿；GitHub 完整门禁需在本阶段提交后确认。

## 1.2 通用 copy-in/copy-out

- [x] 新增 `kernel_user_range_check(ctx, va, len, access)`、`kernel_copyin()`、`kernel_copyout()`。
- [x] 检查：地址加法溢出、用户地址范围、8 字节对齐、跨页范围、code/stack 读写权限、用户上下文页池槽位。
- [x] 约束：输入完整 copy-in 后才校验；失败不修改用户输入；输出失败不消费消息。
- [x] endpoint send/wait 已迁移到通用接口；syscall 层不再直接调用 `arch_user_frame()`。
- [x] 为 motion_apply/object_read 预留同一套接口，不在每个 syscall 重写指针逻辑。

**验收证据**：双架构 QEMU 新增并通过对齐栈范围、copyin、copyout、代码页禁止写、未对齐拒绝、地址溢出拒绝断言；riscv64 373 项 / x86_64 391 项，全 `kernel failures = 0`。

## 1.3 初始化顺序与生命周期

- [x] 在 x86_64/riscv64 `kernel_main()` 的基座初始化阶段显式调用 `kernel_endpoint_init()`，不再依赖 `.bss` 零初始化。
- [x] 重复初始化语义固定为幂等：不重置活动端点、队列、sequence 或世代；这是避免 warm reset/测试重入静默复活旧句柄的安全选择。
- [x] C-04b 回归增加重复初始化后活动句柄仍有效（空队列返回 E_AGAIN，而非 E_DEAD）。

**验收证据**：源码双架构接线完成；C-04b 本地回归已验证；完整 CI 门禁待本提交确认。

---

# 2. 第二优先级：C-04 第二阶段——阻塞 wait 状态机

> 依赖：1.1 独立内核时钟、1.2 copy-in/copy-out。不要在 syscall 派发函数中写 busy loop。

## 2.1 先写状态设计

- [x] 增加上下文状态：`KERNEL_CTX_WAITING`。
- [x] 定义状态转换：

```text
RUNNING
  └─ endpoint_wait(queue empty, timeout > 0) → WAITING
WAITING
  ├─ message arrives → READY
  ├─ deadline expires → READY
  ├─ context exits → EXITED
  └─ endpoint revoked/invalid → READY with error
```

- [x] 上下文保存：`wait_endpoint`、`wait_deadline_ns`、`wait_output_va`、`wait_output_size`（实现以输出 VA+长度成对保存，结果写入 `preempt[]` 返回寄存器槽，不设 `wait_result`/`wait_reason` 字段——与 2.2 最后一条一致）。
- [x] 调度器只调度 READY；WAITING 不消耗时间片、不触发 watchdog 误杀（rotate 只挑 READY+PREEMPTABLE；user_tick/watchdog 只作用于 RUNNING 的当前上下文；C-04c/C-04d 跨多 tick 等待正常返回佐证）。

## 2.2 实现 park/wake

- [x] 空队列 + timeout=0：立即 E_AGAIN。
- [x] 空队列 + timeout>0：保存等待记录并切回 boot/executor。
- [x] send 成功后唤醒匹配 endpoint 的 WAITING receiver。
- [x] 调度循环唤醒已到期等待者并交付 E_TIMEOUT。
- [x] 消息与到期同时发生时，已有消息优先。
- [x] wait 失败（E_INVAL/E_PERMISSION/E_DEAD）不进入 WAITING。
- [x] 真实返回值在恢复用户现场前写入返回寄存器槽，内部 park 哨兵不泄漏到 ABI。

## 2.3 回归矩阵

- [x] 空队列 timeout=0 → E_AGAIN（已有 C-04b/首版测试）。
- [x] 空队列 timeout>0 → 到期 E_TIMEOUT（C-04c）。
- [x] wait 期间 send → 返回 0 + 完整消息（C-04d）。
- [x] 两个 waiter → 只唤醒一个，另一个继续等待（C-04e：send+wake(ep_a) 后 y1 被唤醒、y2 不得误唤醒；单条消息只分配给 y1、队空；y2 保持 WAITING 至 deadline 后交付 E_TIMEOUT。注：同一端点上两个 waiter 需跨上下文权限，属第 3 优先级 capability 阶段）。
- [x] wait deadline 溢出 → E_OVERFLOW。
- [x] endpoint 被撤销/上下文退出 → waiter 有明确结果，不永久卡死（C-04f：真实 syscall park 后以 `kernel_endpoint_reset_for_test()` 模拟端点消失/世代失效，waiter 退出且返回槽为 E_DEAD；产品尚无 revoke API，撤销入口随 capability 阶段落地。等待上下文退出路径由 `kernel_ctx_exit` 清 wait 字段 + C-04c/d 的「恢复后正常退出」覆盖）。
- [x] wait context 被时间片切出后能恢复到 ecall/int 之后，而不是重复 syscall。
- [x] 双架构寄存器保持回归仍全绿。

**验收证据**：C-04c/C-04d/C-04e/C-04f 双架构 QEMU 全绿（本地：12+5 项 C-04e/f 断言、`kernel failures = 0`；C-04c/d 另经 CI run 51238729581 零注解）；2.3 全部行已闭合，唯一保留的限制是「同一端点两个 waiter」与真实撤销 API 属第 3 优先级 capability 阶段。

---

# 3. 第三优先级：C-04 capability 权限模型

> 依赖：2 完成。当前“创建者独占”保持不变，作为兼容基线。

## 3.1 权限对象

- [ ] 定义 capability 记录：`endpoint_handle + subject_context + rights + generation`。
- [ ] 权限位：`OWN`、`SEND`、`RECEIVE`、`DELEGATE`。
- [ ] capability 绑定完整世代句柄，旧世代自动失效。
- [ ] 创建者初始获得 OWN/RECEIVE/SEND。

## 3.2 委托与撤销

- [ ] 增加最小 DELEGATE 接口或内核内部授权入口。
- [ ] 支持只授予 SEND，不自动授予 RECEIVE/OWN。
- [ ] 支持撤销；撤销阻止未来操作，不回滚已入队消息。
- [ ] owner 退出后的策略必须明确：销毁、转移 root service、或永久退休。
- [ ] capability 表满、世代过期、权限不足各自返回明确错误码。

## 3.3 回归矩阵

- [ ] A 只能 SEND，不能 WAIT。
- [ ] B 只能 RECEIVE，不能 SEND。
- [ ] C 无任何权限，send/wait 均 E_PERMISSION。
- [ ] 撤销后立即生效。
- [ ] 旧 capability 不能命中新端点。
- [ ] owner 退出后的 endpoint 行为符合文档。

---

# 4. 第四优先级：端点与 syscall 完整性

- [x] 输入缓冲失败/成功均保持不变。
- [x] 8 字节指针对齐强制。
- [x] 公共 ABI 队列上限与内核实现统一为 16。
- [x] 格式非法句柄 E_INVAL。
- [x] 死世代句柄 E_DEAD。
- [x] 队满 E_AGAIN，不覆盖、不推进 sequence。
- [x] FIFO 顺序、sequence 1/2 回归。
- [ ] 增加 endpoint 表满 E_LIMIT 测试。
- [ ] 增加世代耗尽/槽退休测试（可用模型注入，避免跑 255 次慢测试）。
- [ ] 增加输出缓冲非法时“消息保留不消费”测试。
- [ ] 增加跨页 copy-in/copy-out 测试（依赖第 1.2 项）。
- [ ] `stats.nosys_calls` 仅统计 E_NOSYS：检查所有新 syscall 失败路径是否仍误增计数。

---

# 5. 第五优先级：发布与门禁纪律

每个后续提交必须执行：

```powershell
Set-Location C:\Users\Administrator\Desktop\os
$env:PATH='C:\msys64\ucrt64\bin;'+$env:PATH
make check-all
```

必要时单独执行：

```powershell
make check-size
make check-slim
make check-brainlink-release
make check-abi
make check-single-core
```

提交前检查：

- [ ] `git status --short` 只包含本次目标文件；
- [ ] 不把临时构建脚本、日志、探针二进制提交；
- [ ] 双架构本地 QEMU 结果保存到证据日志；
- [ ] CI Build 与 QEMU workflow 均 success；
- [ ] 文档中的容量、错误码、超时语义与代码一致；
- [ ] 发布镜像尺寸预算按实测值 + 明确余量，不通过静默放宽预算掩盖增长；
- [ ] 如果 CI 失败，先按注解定位，不把故意 MMU 探针异常误判为崩溃。

---

# 6. 真机路线（冻结解除后才能执行）

> 当前硬件路线冻结。以下清单只作为未来输入，未执行前不得标记完成。

## 6.1 启动与控制台

- [ ] 确认 fw_dynamic/BOOT0/BSP 衔接；保存实际启动日志。
- [ ] UART0 基址、reg-io-width、reg-shift 与 BSP 实测一致。
- [ ] 115200n8 稳定输出 10 分钟，无丢字节。
- [ ] 复位后第一条 DONos 日志可重复出现。

## 6.2 时钟与中断

- [ ] timer tick 频率实测并与 kernel_now_ns 对照。
- [ ] PLIC/中断号以实际 BSP/DTS 为准，不使用 QEMU 撞号假设。
- [ ] watchdog 可在真机触发并安全回到 executor。
- [ ] 中断风暴/丢中断有计数和超时保护。

## 6.3 I²C/GPIO/PWM

- [ ] I²C2 基址和 PB0/PB1 pinmux 由手册/BSP确认。
- [ ] 先做 I²C bus recovery，再做设备 probe。
- [ ] PWM 控制器基址完成手册/BSP核实；未核实前不写 PWM 寄存器。
- [ ] PWM 引脚复用表完成核实；未核实前不输出非零占空比。
- [ ] 示波器确认零输出和非零输出，再接限流电源和电机。
- [ ] 所有电机测试前有硬件急停、限流、零命令重发。

## 6.4 真实串口/BrainLink

- [ ] 物理串口帧分包、丢帧、乱序、坏校验、断线重连验证。
- [ ] 断线后任务自持验证。
- [ ] CANCEL 在真实设备时间常数下重新评估；不能把 icount 结果当真机结果。
- [ ] 每个测试记录 guest/host/板上时钟、序号、位置、停止确认时间。

---

# 7. 每项完成的提交模板

```text
## [x] <条目名称>

- 实现文件：
- 设计文档：
- 依赖：
- 本地验证：
- CI run：
- 双架构结果：
- 体积/性能变化：
- 已知限制：
- commit：
- 更新日期：
```

# 8. 推荐执行顺序

```text
1. 独立 kernel_now_ns
2. 通用 copyin/copyout
3. WAITING 状态机设计
4. endpoint wait park/wake
5. endpoint 表满/槽退休/输出原子性回归
6. capability SEND/RECEIVE/OWN/DELEGATE
7. 发布门禁与尺寸复核
8. 解除硬件冻结后再做 UART → timer → PLIC → I²C → PWM → 电机
```

# 9. 变更日志

```text
2026-12-23 | 2.3 两个 waiter / endpoint 消失 | [ ]→[x]（C-04e/C-04f 本地双架构全绿 + CI 双绿） | be2cee1 + 99cdbe6 | Build run 51270920786 / QEMU run 51270921004（零注解）；本地 12+5 断言、kernel failures = 0 | 同一端点两个 waiter 与真实撤销 API 属 capability 阶段
2026-12-23 | 2.1/2.2/2.3 C-04 WAITING park/wake | ~→x（本地双架构 QEMU + CI 双绿） | 130f9dc + 8616af4 | Build run 51238729690 / QEMU run 51238729581（零注解） | 当时仍缺两个 waiter 与撤销语义（已由 C-04e/C-04f 闭合）
```
