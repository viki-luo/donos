# DONos 系统调用 ABI v1（未发布修订）

权威布局为 `include/donos/abi_v1.h`。v1 尚未发布，因此本次可修正草案而不提升版本。endpoint_*（3/4/5）已实现 C-04 首版（端点表、世代句柄、FIFO、创建者权限）；权限系统与跨上下文 IPC 其余语义仍未实现。ABI 不采用路径或文件描述符。

## 1. 入口与寄存器

| 项目 | x86_64 | riscv64 |
|---|---|---|
| 指令 / 调用号 | `int 0x80` / RAX | `ecall` / a7 |
| 参数 1–6 | RDI, RSI, RDX, RCX, R8, R9 | a0–a5 |
| 有符号 i64 返回 | RAX | a0 |
| 保留寄存器 | 除 RAX 外全部通用寄存器，含 RSP | 除 a0 外全部通用寄存器，含 SP、a7 |
| 返回 | iretq 到中断后的 RIP | sepc 增加 4 后 sret，不能重复 ecall |

x86 参数4为 RCX，而不是 syscall 指令约定的 R10。用户入口栈16字节对齐；x86 用户代码禁用 red zone，riscv 用户 SP 保持16字节对齐。内核使用独立栈，不能沿用不可信用户栈。浮点和向量首版不支持，用户编译禁止生成相关指令，违反时受控终止该上下文；后续实现必须防止寄存器泄漏。

返回时内核验证 CS/SS、用户地址与特权状态，保留正常用户标志，禁止通过 RFLAGS 的 IOPL/NT 或 sstatus 的 SPP/SUM 等获得更高权限；内核不可照抄用户提交的特权位。异常与参数校验不能破坏保留寄存器。已核实（QEMU 自检）：系统调用往返后用户 RFLAGS 的 IOPL/NT/VM 残留为零；U 态读 sstatus 非法指令受控终止（SPP/SUM 无泄漏）；CPL3 popfq 置 IOPL 在 QEMU 中被静默屏蔽而非 #GP——该路径的硬件行为移至真机清单核实。

## 2. 调用表

未使用参数寄存器必须为0。成功返回非负，失败为负错误码。

sys_yield（6）的语义：调用后完整用户现场被保存，控制权立即回到引导上下文（执行服务）；上下文保留、由轮转调度再次切入，恢复后从陷入返回点继续并得到返回值 0。这不是占位返回，而是真实的协作式让出。

| 号 | 名称 | 参数 | 成功 |
|---:|---|---|---|
| 1 | sys_motion_apply | input_ptr, input_size | 0 |
| 2 | sys_object_read | wire, output_ptr, output_size | 0 |
| 3 | sys_endpoint_create | capacity, flags | endpoint（1..INT64_MAX） |
| 4 | sys_endpoint_send | endpoint, input_ptr, input_size | 0 |
| 5 | sys_endpoint_wait | endpoint, output_ptr, output_size, timeout_ns | 0 |
| 6 | sys_yield | 无 | 0 |
| 7 | sys_exit | status | 不返回 |
| 8 | sys_time_read | 无 | 内核单调纳秒（<=INT64_MAX） |

`sys_time_read` 使用架构单调内核时钟，与物件执行时钟分离：x86_64 当前以 PIT 100Hz tick 换算纳秒，riscv64 使用 time CSR。`object_now_ns()` 仅服务物件周期推进与反馈时间轴，不能作为 syscall 超时或内核调度时钟。

endpoint（C-04 首版）：端点表 4 个槽、世代句柄（不复用）、每端点 FIFO（容量 1..16，队满 E_AGAIN 不覆盖）。`input_ptr`/`output_ptr` 为栈页内 144 字节消息缓冲，内核经用户页别名校验（VA 范围检查 + 池地址换算 + **8 字节对齐**，未对齐 E_INVAL）。入队成功时内核回填消息的 `source=sender` 与每端点递增 `sequence`（从 1 开始）。权限首版：仅创建者可读可写。wait 的 `timeout_ns=0` 为单次轮询，队空 E_AGAIN；`timeout_ns>0` 时用户上下文进入 WAITING park，由调度器在消息到达或 deadline 后恢复并返回 0/E_TIMEOUT。死世代句柄（槽位退休或世代不匹配）返回 **E_DEAD**；格式非法的句柄返回 E_INVAL；发送失败（含队满/权限/校验拒绝）不得清空调用方输入缓冲。

capacity=1..16，create flags=0。未知调用返回 E_NOSYS。time_read 超出有符号返回范围时返回 E_OVERFLOW，不返回负时间。端点句柄的编码和分配必须限制到 INT64_MAX；0无效，世代耗尽退休，不复用旧身份。物件 wire 使用完整u64值，与端点句柄不同。

## 3. 数据布局

只支持64位小端目标，固定宽度整数，结构自然对齐8字节；不使用跨边界指针、long、bool或编译器枚举。输入、输出大小精确匹配，不接受过短/过长结构。头部均为 `u32 abi_version=1, u32 size_bytes`。

### 运动事件 donos_motion_v1：96字节

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=96 |
| 8,16 | u64,u64 | wire, frame（0世界） |
| 24,32 | u64,u64 | issued_at_ns, duration_ns（受理窗口） |
| 40,44 | u32,u32 | dof（1..6）, reserved0=0 |
| 48 | i64[6] | motion_q（前三轴m/s，后三轴rad/s，Q32.32） |

dof之后分量为0。未来事件、零窗口为E_INVAL，端点加法溢出E_OVERFLOW，超过含端点窗口E_DEADLINE。所有合法i64位模式允许进入结构层，设备能力和数值换算层仍可拒绝；不在 ABI 里钳制。受理后窗口结束不撤销既定运动。

### 物件快照 donos_object_v1：136字节

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=136 |
| 8 | i64[3] | position_q（米） |
| 32 | i64[4] | orientation_q（单位四元数w,x,y,z；全零未申报） |
| 64,88 | i64[3],i64[3] | linear_q, angular_q |
| 112,120 | u64,u64 | sample_success_at_ns, observed_at_ns |
| 128,132 | u32,u32 | sample_status, flags |

sample_status：0 UNTRIED、1 OK、2 FAILED、3 NO_CALLBACK。flags：bit0 SAMPLE_VALID、bit1 DEVICE_ATTACHED，其他0。**没有 FEEDBACK_FRESH 标志**。物件报告事实，大脑自行判断：当前设备有效、有成功样本、最近一次尝试OK、observed>=success且年龄不超过自己的阈值。SAMPLE_VALID不等于当前新鲜。没有成功样本时success=0且valid=0，不能仅由时间0判定有效性。

### IPC donos_message_v1：144字节

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0,4 | u32,u32 | abi_version, size_bytes=144 |
| 8,16,24,32 | u64各 | sequence, source, destination, issued_at_ns |
| 40,44 | u32,u32 | kind, flags=0 |
| 48 | u64[12] | payload（96字节） |

kind=0 opaque、1 motion；其他拒绝。发送时source/sequence必须0，destination必须等于endpoint参数，内核在成功入队时填写可信来源和队列序号；序号从1开始，溢出拒绝，不推进。opaque为完整96字节；motion以96字节运动结构编码，接收服务另行检查结构及受理窗口。使用memcpy到独立结构，不通过不兼容类型指针强转解码。

IPC发送成功只表示入队，不表示物件接受运动。sys_motion_apply 是唯一面向用户的直接运动入口；通用IPC不会自动绕过能力检查调用base_apply，接收服务需要独立授权。物件命令序号与IPC序号完全分离。payload无内核指针语义，内核不得把任意整数当内核地址解引用。

## 4. 权限与生命周期

权限实现待后续阶段。调用身份取当前内核上下文，不接受用户自报；按当前上下文+完整接线世代句柄查能力。apply要求目标APPLY、非世界参照READ；object_read要求READ。端点采用独立SEND/RECEIVE/OWN权限，创建者获得OWN/RECEIVE，启动根服务可授予SEND；八调用表暂不开放用户委托接口。ATTACH/DELEGATE只预留权限位，未来接口未实现。

权限不足E_PERMISSION；死世代E_NO_WIRE/E_DEAD。撤销和退出阻止未来操作，不回滚已受理运动。设备替换不能继承旧反馈、定时任务或停止确认。根启动授权、权限撤销和故障恢复必须有独立测试，不能由布局门禁宣称完成。

## 5. 缓冲区、原子性与等待

用户缓冲指针8字节对齐，精确长度；检查pointer+length溢出、规范用户地址范围和所需读写页权限。输入完整copyin后才校验和提交，不能直接解引用。输出copyout可能在故障时已部分写入用户内存；返回E_INVAL，用户必须丢弃整个输出。内核逻辑更新不提交；接收copy失败时保留原消息，只有完整copy成功后才消费。单核实现需在复制期间避免映射变化，未来并发必须固定映射或采用等价保护。

有限相对timeout_ns，0轮询，不提供无限等待。checked u64计算now+timeout，溢出E_OVERFLOW，绝不静默回绕。每次检查顺序：端点/权限与缓冲合法性，已排队消息，到期；因此相等时已有消息优先，轮询无消息E_AGAIN，非零到期E_TIMEOUT。队满发送E_AGAIN，不覆盖或分配序号。内核自身单调时钟溢出属于受控平台故障，不能把回绕当新纪元。

## 6. 错误及证据

E_INVAL=-1，E_NO_WIRE=-2，E_NO_FRAME=-3，E_PERMISSION=-4，E_AGAIN=-5，E_TIMEOUT=-6，E_OVERFLOW=-7，E_DEAD=-8，E_NOSYS=-9，E_LIMIT=-10，E_DEADLINE=-11；以公共头文件宏为准。内部motion_status_t通过显式转换映射，不能硬转。错误不意味着已停止或反馈为零。

`make check-abi`：双架构编译布局/端序/宽度探针，宿主纯结构验证和载荷往返，宽度/载荷/保留位三个变异检查。它不验证用户地址、权限、排队、寄存器保存或特权隔离，这些是故障矩阵中的待实现运行时验收项。

