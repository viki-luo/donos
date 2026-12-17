# 外部大脑串口协议（R3/R4）

[English](brain-link.en.md)

## 1. 边界

大脑是 QEMU 之外的独立宿主程序，DONos 在执行层自持任务。链路断开只意味着没有新字节；已受理任务继续由执行层推进。通信处理不阻塞执行服务。

任务引擎与链路是**产品机制**：它们编入 `SELFTEST=0` 的发布固件并在主循环运行（`make check-brainlink-release` 用发布镜像跑本文件的整套验收）。当前范围：单根内核自持演示轴、单活动任务；没有能力系统、多轴选择或端点 IPC。它们属于后续 C-04/IPC。

## 2. 帧

全部小端。请求与回执采用同一格式：

| 字段 | 长度 |
|---|---:|
| `ver=1` | 1 字节 |
| `type` | 1 字节 |
| `seq` | 1 字节 |
| `payload_len` | 1 字节 |
| `payload` | 0..32 字节 |
| `checksum` | 2 字节 |

`checksum` 是帧头和载荷逐字节和的低 16 位。只有完整且校验通过的帧才会改变任务状态。半包接收空闲超过 100 ms 会以 `BL_REJ_RX_TIMEOUT` 拒绝并复位接收状态机，不触碰已受理任务；后续合法帧可重新同步。

### 请求

- `type=0x01 BL_REQ_TASK`：载荷 32 字节，依次为 `request_id:u32`、`target:i64`、`tolerance:i64`、`rate:i64`、`period_ns:u32`。位置和速率为 Q32.32。
- `type=0x02 BL_REQ_QUERY`：空载荷。
- `type=0x03 BL_REQ_CANCEL`：空载荷。取消当前活动任务（发出停止请求、置 `cancelled`）；幂等——无活动任务时同样回 ACCEPT。

### 忙碌与替换语义

活动任务（已受理、未完成、未取消、无故障）存在时，携带**新** `request_id` 的任务请求被拒绝（`BL_REJ_BUSY`），活动任务原样保留；替换必须先 CANCEL 或等任务完成。同一 `request_id` 的重发永远回 ACCEPT（去重优先于忙碌判定），不重启任务。`request_id` 由大脑保证会话内唯一；DONos 重启后 `last_request` 归零、任务不跨重启存续（重连即视为新会话）。

### 回执

回执帧在串口上编码为十六进制行（每字节两个 hex 字符加换行）。

- `0x81 ACCEPT`：`request_id:u32`。重复请求只回执，不重启任务。
- `0x82 REJECT`：`request_id:u32`、`len_seen:u8`、`reason:u8`。
- `0x83 STATUS`：载荷 16 字节，依次为 `request_id:u32`、`done:u8`、`command_zero:u8`、`stop_requested:u8`、`stop_confirmed:u8`、`fault:u8`、`target_reached:u8`、`stop_unconfirmed:u8`、`cancelled:u8`、`position_m:i32`。

`done` 表示「到位保持且停止已确认」：设备模式下要求停止请求之后的新鲜零速采样，无设备模型以零命令被接受为确认。`target_reached` 只表示位置误差进入容差，与停止确认独立。`fault` 取任务故障枚举值（0=无）。`position_m` 是位置的整数米部分；精确位置仍由物件状态接口提供。

任务替换语义：新的 `request_id` 替换当前任务（取消并替换）；被拒绝的请求（越限、参数非法）不影响活动任务——其目标、状态和命令保持不变。

## 3. 安全与停止

任务可配置整体超时、堵转超时和最大反馈年龄。故障锁存后请求零速。停止请求、设备接受零速、反馈确认停止是不同事实；停止请求之后的新鲜零速反馈才能确认停止，失效或陈旧反馈只能报告未确认。

## 4. 宿主机验收

先构建自检镜像，再运行：

```sh
python3 tools/brain_link.py --arch x86_64
python3 tools/brain_link.py --arch riscv64
```

脚本启动 QEMU、等待主循环、提交任务并关闭连接；随后重连查询完成，再验证重复请求不重启、半包断连不受理。串口原文保存为 `build/brainlink-<arch>-serial.log`。

## 5. 证据边界

内核自检直接注入字节，宿主机工具走真实 TCP 串口后端。两者共同覆盖协议解析、断开后自主完成、重发去重和半包断连。当前未注入真实电气断线，也不声称真实电机的停止距离、总线时序或硬件安全等级已获验证。
