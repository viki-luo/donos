# 真实单轴台架验收方案（P3）

[English](hardware-bench.en.md)

## 1. 目标与边界

在真实主控板 + 电机 + 驱动器 + 编码器上，验收软件侧已在 QEMU 中证明的核心承诺：

- 大脑（外部宿主程序）断开后，DONos 独立完成已受理的"到指定位置后停止"任务；
- 堵转、反馈失效、限位触发本地保护优先中止；
- 停止请求与停止确认分离，不伪造"已停止"。

边界：本方案不包含电气安全认证、急停硬件设计认证、断电保持（抱闸/刹车）选型；这些与整机安全相关，需在台架数据基础上另行设计。

## 2. 架构匹配约束（决定主控板选型）

当前 DONos riscv64 移植的硬性依赖：

| 依赖 | 出处 | 说明 |
|---|---|---|
| RV64IMA(C) 指令集 | 移植目标 `rv64imac` | RV32 不可用（陷阱帧与指针宽度为 64 位） |
| Sv39 分页 | C-02 用户隔离（页表构造） | 用户态隔离完全建立在分页上；无 MMU 的芯片跑不了现有人口隔离模型 |
| SBI 启动约定 | `boot.S` + OpenSBI（QEMU `-bios default`） | 真机可用 T-Head 的 OpenSBI D1 分支替代 |
| 16550 兼容 UART | `console.c` | QEMU virt 在 0x10000000；全志 D1s 在 0x02500000，同为 16550 兼容 |
| CLINT/SBI 定时器 | `trap.c`（SBI TIME 扩展） | D1s 同样经 SBI TIME |

**结论：主控板必须是带 MMU（Sv39）的 RV64 芯片。** K210（RV64IMAC，无 MMU）虽便宜且指令集匹配，但跑不了现有用户态隔离模型——选它等于新开一个"无页表移植"，丢掉 C-02 的核心保证，不作为首验目标。

### 已核实事实（官方来源）

来源：Sipeed 官方 Wiki「Lichee RV - Nezha CM」页（wiki.sipeed.com/hardware/zh/lichee/RV/RV.html，2026-12-17 版本）。

| 事实 | 内容 | 对 DONos 的意义 |
|---|---|---|
| 正确 SKU | **Lichee RV（Nezha CM 核心模组）**，可配 Dock 或 86 Panel 底板 | 首版文档误写为 "LicheePi Zero（D1s）"——那是另一条产品线，已修正 |
| SoC | 全志 D1，玄铁 C906，1 GHz | RV64 ✓，MMU/Sv39 ✓ |
| 内存 | 核心板 512 MB DDR3 | 远大于内核需求 |
| 启动介质 | TF 卡槽（官方已验证至 1 TB），FEL 按键进入下载模式 | BootROM → TF 卡上的 OpenSBI（T-Head D1 分支）→ boot.S |
| USB | Type-C OTG（USB0）+ USB Host | 供电 + 可选调试 |
| 系统镜像 | Tina Linux / Debian / YoC RTOS | 官方 BSP 含 OpenSBI 构建 |
| 烧录流程 | PhoenixCard（Windows）+ TF 卡「启动卡」模式；启动链日志可见 `BOOT0 is starting`（BootROM → BOOT0 → …） | 官方 [flash.html](https://wiki.sipeed.com/hardware/zh/lichee/RV/flash.html) |
| OpenSBI 构建约定 | mainline OpenSBI 经 **generic 平台**支持 T-HEAD C9xx（含 C906）：`CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic make`；generic 平台为 FDT 驱动 | mainline OpenSBI `docs/platform/thead-c9xx.md`（github.com/riscv-software-src/opensbi） |

### 待核实（采购前必须补齐，未核实不得写"已支持"）

| 项 | 为什么重要 | 现状 |
|---|---|---|
| DRAM 基址与 OpenSBI 跳转地址 | QEMU virt 的 DRAM 从 0x80000000 起，D1 的 DRAM 起点不同（社区一致说法为 **0x40000000**）——`linker.ld`、`mmu.c`、`user.c` 里写死的 0x80000000 必须板级化 | 社区一致；D1 手册原文未直接取得（linux-sunxi.org 宕机），按手册核对后升级为已核实 |
| UART 基址/时钟/引脚复用 | 现写 0x10000000（QEMU virt）；社区一致说法为 sunxi UART 在 **0x02500000** 一带 | 同上：需按 D1 手册与引脚复用表核对 |
| OpenSBI fw_dynamic 在 BOOT0 之后的装载/跳转约定 | boot.S 假设进 S 态（a0=hartid, a1=dtb）；D1 链路为 BootROM → BOOT0 → OpenSBI → boot.S | 已核实到「generic 平台 + FDT」这一层；fw_dynamic 与 BOOT0 的衔接需按实际 BSP 构建 |
| GPIO/PWM/I²C 引脚复用表 | AS5600（I²C）与 PWM 输出的具体引脚 | 需引脚复用表 |

## 3. 采购清单（预算 100 元内：主控板/驱动器/编码器）

| 项 | 推荐 | 作用 | 参考价 |
|---|---|---|---|
| 主控板 | Sipeed **Lichee RV**（Nezha CM 核心模组，全志 D1 / C906，512 MB DDR3；建议配 Dock 底板） | 运行 DONos riscv64 发布镜像 | 以本地货源为准（首版文档误写为 "LicheePi Zero"，已按官方 Wiki 修正） |
| USB 转串口 | CH340/CP2102 小板 | 大脑链路（brain_link 经 PC 串口） | 约 3–8 元 |
| 驱动器（有刷直流） | TB6612FNG 模块 | PWM + 方向，双通道 | 约 5–8 元 |
| 驱动器（步进） | ULN2003（28BYJ-48）或 A4988 | 脉冲/半步驱动 | 约 3–10 元 |
| 编码器 | AS5600 磁编码器（I²C） | 位置反馈（磁环贴电机轴） | 约 10–15 元 |
| 杂项 | 杜邦线/排针/面包板 | 接线 | 约 5 元 |

预算判断：

- 若电机**自带**霍尔/光电编码器：AS5600 可省，总价约 107–122 元，贴近预算；
- 若需外购 AS5600：约 120–135 元，超预算 20–35 元；
- 压回预算的选项：等主控板活动价/散板，或把编码器列入第二轮采购。**不建议**为凑预算改选无 MMU 的芯片——那会静默丢掉已验收的隔离与保护语义。

（价格为常见区间，下单前请以本地实际货源为准；本文不绑定具体店铺。）

电机类型是驱动器选型的**唯一待定项**：有刷直流选 TB6612FNG，步进按上述二选一，无刷（需电调+协议）超出本阶段范围。请确认电机类型后再下单。

## 4. 软件移植工作（board 层）

发布镜像运行在 QEMU virt 上；真机需要一块 board 支持层，不动语义代码：

| 工作 | 内容 | 复杂度 |
|---|---|---|
| ~~`arch/riscv64/board/` 新层~~ **已完成（参数化）** | `BOARD ?= qemu_virt`（默认，全部地址与现值一致）；`board/d1/board.h` 存根已就位（数值待手册核实，只证明可编译） | ~~中~~ 剩余：按手册核实 d1 数值 |
| 启动路径 | BootROM → BOOT0（TF 卡）→ OpenSBI（mainline，`PLATFORM=generic`）→ `boot.S`；烧录用 PhoenixCard | 中（首次烧录与启动调试是主要时间成本） |
| `console.c` | ~~UART 基址板级化~~ 已完成（`BOARD_UART_BASE`）；补初始化（波特率/分频） | 小 |
| `mmu.c`/`user.c` | ~~DRAM/ECAM 基址板级化~~ 已完成（`BOARD_DRAM_BASE`/`BOARD_HAS_PCI`，无 PCI 板卡编译期剔除） | 已完成 |
| PWM/驱动接口 | `motion_device_ops_t` 的 `set_velocity`：占空比映射速度；AS5600 的 `sample_at`：角度→位置换算 | 中（单位换算只在设备层，遵守决定 35） |
| I²C（AS5600） | 最小位带或硬件 I²C 驱动 | 中 |

语义代码（base/、kernel/task.c、kernel/brainlink.c）**零修改**——这正是分层的目的：设备换真，机制不变。

## 5. 台架验收步骤（对应 QEMU 证据的硬件版）

| # | 场景 | 通过标准 |
|---|---|---|
| B-01 | 启动 | 发布镜像从 flash 启动，live 循环运行，串口可交互 |
| B-02 | 大脑受理 | brain_link.py 经真实串口受理目标（回 ACCEPT） |
| B-03 | 断线自治 | 大脑断开后电机独立到达目标位置并停止 |
| B-04 | 停止确认 | 停止请求后的新鲜编码器零速反馈才报告 done |
| B-05 | 堵转 | 手按电机轴，堵转保护中止并记录 |
| B-06 | 反馈失效 | 拔磁环/断编码器线，任务中止且不伪造"已停止" |
| B-07 | 限位 | 实测位置越过软限位即本地中止 |
| B-08 | 重发 | 断线重连后重发同一 request，不重复执行 |
| B-09 | 半包 | 半包后断开重连，不受理、可恢复 |
| B-10 | 重启 | 断电重启：识别为新会话，任务不自动续跑（A-12 语义） |
| B-11 | 时序 | 记录故障触发→停止请求→驱动接受→反馈确认的时间链 |
| B-12 | 边界声明 | 报告停止距离/剩余行程，作为后续安全设计的输入 |

## 6. 证据与签收

每项场景留存：串口日志（brain_link 的 serial log）、视频或照片、测量数据。全部通过后，在 CHANGELOG 记录台架结果与剩余限制；此后 DONos 的"完成"报告才允许绑定真实电机的物理事实。
