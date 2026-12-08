# DONos 系统调用 ABI v1

本文冻结第一版用户态 ABI。它是后续实现的契约，**不表示这些系统调用已经在内核中实现**。ABI 不使用文件描述符、路径或 `ioctl`。

## 1. 调用约定

| 项 | x86_64 | riscv64 |
|---|---|---|
| 指令 | `int 0x80` | `ecall` |
| 调用号 | `RAX` | `a7` |
| 参数 1–6 | `RDI, RSI, RDX, RCX, R8, R9` | `a0–a5` |
| 返回值 | `RAX`，有符号 64 位 | `a0`，有符号 64 位 |
| 返回地址 | `iretq` 返回用户 RIP | `sret` 返回 `sepc` |

参数是 64 位无符号位模式；返回值是非负成功值或负错误码。内核必须保存 ABI 声明为非易失的寄存器。除约定寄存器外，不得把用户寄存器内容当内核指针使用。

x86_64 选择 `int 0x80` 是因为现有 IDT/iretq 路径可复用，参数 4 使用 `RCX`，不是 `syscall` 指令的 `R10`。未来更换入口必须提升 ABI 版本，不能悄悄改变寄存器含义。

## 2. 通用规则

- 所有结构体的前两个字段都是 `u32 abi_version` 和 `u32 size_bytes`；v1 中 `abi_version=1`。
- 结构体大小以字节计，保留字段必须为 0，非零保留字段返回 `DONOS_E_INVAL`。
- 所有输入输出指针均为用户虚拟地址。内核先验证用户范围、长度、对齐和可访问性，再复制；不得直接解引用用户指针。
- 写回结构体时，只有整个操作成功才提交；失败不得留下半份更新。
- 事件和消息不包含内核指针。句柄、上下文、端点和地址空间均有世代号，旧句柄不得复活。
- `sys_time_read` 返回单调纳秒值。超过有符号 64 位可表示范围时返回 `DONOS_E_OVERFLOW`，不得回绕成负时间。
- 不接受未来事件；`duration_ns=0`、受理端点回绕或已过期均按错误处理。窗口之后不会自动撤销已接受运动。
- 退出执行上下文只撤销未来命令权限，不撤销物件已接受运动。

## 3. 调用号与参数

| 名称 | 编号 | 参数 | 成功返回 |
|---|---:|---|---|
| `sys_motion_apply` | 1 | `event_user_ptr` | 0 |
| `sys_object_read` | 2 | `wire, output_user_ptr` | 0 |
| `sys_endpoint_create` | 3 | `queue_capacity, flags` | 端点句柄 |
| `sys_endpoint_send` | 4 | `endpoint, message_user_ptr, message_size` | 0 |
| `sys_endpoint_wait` | 5 | `endpoint, message_user_ptr, timeout_ns` | 0 |
| `sys_yield` | 6 | 无 | 0 |
| `sys_exit` | 7 | `status` | 不返回 |
| `sys_time_read` | 8 | 无 | 当前纳秒值 |

未知调用号返回 `DONOS_E_NOSYS`。

`sys_endpoint_create` 的容量范围为 1–64，`flags` 必须为 0。`sys_endpoint_wait` 在队列无消息且尚未到期时等待；`timeout_ns=0` 只尝试一次并返回 `DONOS_E_AGAIN`，端点失效返回 `DONOS_E_DEAD`，到期返回 `DONOS_E_TIMEOUT`。

`sys_endpoint_send` 队满返回 `DONOS_E_AGAIN`，不得覆盖旧消息，也不得因此推进物件命令序号。发送和返回错误不能同时被记成物件已受理。

## 4. 运动事件 v1（96 字节）

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 96` |
| 8 | `u64` | `wire` |
| 16 | `u64` | `frame`，0 表示世界系 |
| 24 | `u64` | `issued_at_ns` |
| 32 | `u64` | `duration_ns`，受理窗口 |
| 40 | `u32` | `dof`，1–6 |
| 44 | `u32` | `reserved0 = 0` |
| 48 | `i64[6]` | `motion_q`，Q32.32 |

`motion_q[0..2]` 为线速度 m/s，`motion_q[3..5]` 为角速度 rad/s。`dof` 之后的位置必须为 0。`frame` 为非零时必须同时满足接线有效和调用者具备相应权限。

## 5. 物件读取结果 v1（128 字节）

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 128` |
| 8 | `i64[3]` | `position_q`，米 |
| 32 | `i64[4]` | `orientation_q`，单位四元数 `{w,x,y,z}`；全零表示未申报 |
| 64 | `i64[3]` | `linear_q`，m/s |
| 88 | `i64[3]` | `angular_q`，rad/s |
| 112 | `u64` | `sample_success_at_ns` |
| 120 | `u32` | `sample_status` |
| 124 | `u32` | `flags` |

`sample_status`：`0=UNTRIED`、`1=OK`、`2=FAILED`、`3=NO_CALLBACK`。

`flags`：`bit0=SAMPLE_VALID`，`bit1=FEEDBACK_FRESH`，`bit2=DEVICE_ATTACHED`，其余位必须为 0。调用者不得把历史值和 `SAMPLE_VALID` 理解为当前新鲜反馈；新鲜度由最新成功采样、最新尝试结果和调用者允许的年龄共同决定。

## 6. IPC 消息 v1（128 字节）

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0 | `u32` | `abi_version = 1` |
| 4 | `u32` | `size_bytes = 128` |
| 8 | `u64` | `sequence` |
| 16 | `u64` | `source` |
| 24 | `u64` | `destination` |
| 32 | `u64` | `issued_at_ns` |
| 40 | `u32` | `kind`，v1 必须为 0 |
| 44 | `u32` | `flags = 0` |
| 48 | `u64[10]` | `payload` |

`sequence` 由发送端点分配，接收方不得伪造已受理序号。`source` 由内核填写，用户提供的值不被信任。`payload` 是 opaque 数据，运动事件使用其自己的 v1 结构；不得通过 payload 传内核地址。

## 7. 错误码

| 名称 | 值 | 含义 |
|---|---:|---|
| `DONOS_E_INVAL` | −1 | 结构、版本、参数或指针非法 |
| `DONOS_E_NO_WIRE` | −2 | 接线不存在或世代不符 |
| `DONOS_E_NO_FRAME` | −3 | 参照系不存在或不可用 |
| `DONOS_E_PERMISSION` | −4 | 权限不足或能力已撤销 |
| `DONOS_E_AGAIN` | −5 | 队列满/空，非阻塞操作暂不能完成 |
| `DONOS_E_TIMEOUT` | −6 | 等待到期或驱动回复超时 |
| `DONOS_E_OVERFLOW` | −7 | 时间、序号或数值运算溢出 |
| `DONOS_E_DEAD` | −8 | 端点、执行上下文或设备已退出 |
| `DONOS_E_NOSYS` | −9 | 未知系统调用 |
| `DONOS_E_LIMIT` | −10 | 超过申报能力或容量上限 |
| `DONOS_E_DEADLINE` | −11 | 命令已超过受理窗口 |

内部 `motion_status_t` 可以映射到这些值，但 ABI 不承诺所有内部错误码永久相同。任何错误都不能被转换成“已停止”或“反馈为零”。

## 8. 版本与兼容检查

后续测试必须覆盖：错误版本、错误结构体大小、非零保留字段、非法 dof、越界指针、过期句柄、撤销能力、未知调用号、队列背压和时间回绕。两个架构必须返回相同语义，即使入口寄存器不同。
