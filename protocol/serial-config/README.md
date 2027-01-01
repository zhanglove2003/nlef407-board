# CC1 串口配置协议 · v1 / sim-v1

适用于 [Windows 原型和模拟设备](../../tools/serial-config/README.md)。[注册表](registry.json) 是命令、错误和字段的唯一机器可读源。[测试向量](vectors.json) 给出五帧可复核数据。所有字段和示例均为模拟值。

**隔离边界**　此配置档只用于同进程内存回环，禁止交给物理串口。模拟档跳过配对，不接受真实口令、证书、设备密钥。实板档须另行协商、认证、使用加密帧和物理授权。设计中的 PAIR / CONFIRM 未实现，绝不降级到本档。详见[实板接入草案](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md)。

## 帧和流

每行由 ASCII 前缀 `@CC1 `、无填充的 Base64url 以及 CR LF 组成。解码后二进制结构为 `<2sBBBBIIHHH` 固定头、payload、4 字节小端 CRC。以下偏移按字节从零计算。

| 偏移 | 大小 | 字段 |
| --- | --- | --- |
| 0 | 2 | magic 固定 43 46（十六进制） |
| 2 | 1 | version 1 |
| 3 | 1 | flags 请求 0、ACK 1、NACK 3。其他位在模拟档必须为 0 |
| 4 | 1 | 命令码，响应回显 |
| 5 | 1 | 保留为 0 |
| 6 | 4 | session_id，HELLO 后非零 |
| 10 | 4 | seq，首次为 1，每个新请求加 1，不允许回绕 |
| 14 | 2 | part_index，从 0 开始 |
| 16 | 2 | part_count，范围 1–16 |
| 18 | 2 | payload_len，仅载荷长度，0–192 |
| 20 | 可变 | 确定性 CBOR，应用消息均为 map |
| 20 + payload_len | 4 | CRC32C，覆盖固定头和载荷 |

头、CRC 按小端编码。CRC32C 使用反射多项式 0x82F63B78，初值和末异或均为 0xFFFFFFFF。ASCII 123456789 的校验值为 0xE3069283。CRC 只检测传输错误。sim-v1 不启用加密位，固件未来启用时将上限扩展到 208 B（含 16 B 标签），预留整行上限 317 B。Stream 可逐字节输入。遇到超长行、断行超时 300 ms 或非法数据后丢弃至换行边界。CRC 错误不执行命令，丢帧由发送端重试。

确定性 CBOR 子集采用最短形式，整数多字节部分按 CBOR 的大端顺序，map 的无符号 0–255 整数键升序、不重复。支持 64 位范围整数、UTF-8、字节串、布尔、数组和 map。容器至多 64 项，根深度为 0，最大深度 4。拒绝不定长、尾随字节、浮点和非最短编码。配置的小数使用百分之一刻度的有符号整数。

## 命令和错误

以下为 CBOR 结构示意，数字键没有引号。tx 与候选标识均为 16 B 二进制。transfer 为非零 uint32。ACK 使用下表消息，NACK 为 `{0:错误码,1:可选字段ID}`，响应保持相同命令、序号和片号。

| 十六进制 | 名称 | 请求与响应 |
| --- | --- | --- |
| 0x01 | HELLO | {0:1} → {0:1,1:schema}，请求 sid=0、seq=1，响应分配新 sid |
| 0x02 | PAIR | 保留，实板配对 |
| 0x03 | CONFIRM | 保留，实板双向确认 |
| 0x04 | GET_CAPS | {} → {0:profile,1:schema,2:字段 ID 列表,3:192,4:2048,5:false}，最后一项表示无实际联网 |
| 0x05 | PING | {} → {} |
| 0x06 | EXIT | {} → {}，结束会话，清除草案 |
| 0x10 | GET_CONFIG | {} → {0:revision,1:字段表} |
| 0x11 | GET_STATUS | {} → {0:revision,1:可回退,2:有暂存} |
| 0x20 | BEGIN | {0:tx,1:base_revision} → {} |
| 0x21 | STAGE | {0:tx,1:字段表} → {}，合并有效字段 |
| 0x22 | VALIDATE | {0:tx} → {0:一次性候选标识} |
| 0x23 | PREVIEW | {0:tx} → {0:{字段 ID:[旧值,新值]}} |
| 0x24 | COMMIT | {0:tx,1:候选标识} → {0:revision} |
| 0x25 | ABORT | {0:tx} → {} |
| 0x26 | TX_STATUS | {0:tx} → {0:状态,1:revision} |
| 0x30 | ROLLBACK | 同 BEGIN，复制上一版本作为候选 |
| 0x31 | FACTORY_RESET | 同 BEGIN，复制出厂默认值作为候选 |
| 0x40 | PUT_PART | {0:transfer,1:33,2:片数据} → {0:下一片号} |
| 0x41 | GET_PART | {0:transfer} → {0:transfer,1:片数据} |
| 0x42 | FINISH_PARTS | {0:transfer,1:总字节数,2:总 CRC32C} → STAGE 的 ACK |
| 0x50 | TEST_NETWORK | {} → {0:SIMULATED_ONLY}，只增模拟动作计数 |

| 十进制 | 错误 | 建议操作 |
| --- | --- | --- |
| 1 | VERSION | 核实协议、模型、字段能力后重连 |
| 2 | AUTH_REQUIRED | 重新建立会话 |
| 3 | INVALID_FIELD | 修正字段或组合 |
| 4 | STALE_REV | 读取新基线 |
| 5 | BUSY | 放弃旧候选或等传输关闭 |
| 6 | TX_UNKNOWN | 只读查询并人工确认 |
| 7 | BAD_STATE | 重新校验预览 |
| 8 | TOO_LARGE | 减小数据量 |
| 9 | BAD_SEQUENCE | 停止并重新握手 |
| 10 | UNSUPPORTED | 隐藏未开放功能 |
| 11 | BAD_PACKET | 检查编码和长度 |
| 12 | NO_HISTORY | 当前无历史可恢复 |
| 13 | TRANSFER | 丢弃片段后重传 |
| 14 | TIMEOUT | 重连后按事务号查询 |
| 15 | STORE_UNAVAILABLE | 禁用写入，诊断介质，实板预留 |
| 16 | BAD_CRC | 丢弃错误帧等待重传 |

## 字段和能力

连接先 HELLO，再 GET_CAPS。客户端检查 version=1、schema=1、profile=sim-v1、字段集合与顺序、192/2048 B 上限及禁止真实联网标记。任一不符停止。配置命令全部走内存回环。字段表按 ID 编码，未传字段保留。禁止把连接状态误解成已通过网络验证。

| ID | 键 | 名称 | 类型 | 范围或枚举 |
| --- | --- | --- | --- | --- |
| 1 | ssid | 网络名称 SSID | text | 1 / 32 |
| 2 | credential | 模拟口令已设置 | bool | 只存是否设置 |
| 3 | ip_mode | 地址分配 | choice | DHCP / Static |
| 4 | address | IPv4 地址 | ipv4 | 单播 IPv4 |
| 5 | prefix | 前缀长度 | int | 1 / 30 |
| 6 | gateway | 网关 | ipv4 | 单播 IPv4 |
| 7 | dns | DNS | ipv4 | 单播 IPv4 |
| 8 | host | MQTT 主机 | host | 域名，最多 63 字节 |
| 9 | port | MQTT 端口 | int | 1 / 65535 |
| 10 | tls | 传输保护 | choice | TLS / Off |
| 11 | period | 上报周期 (秒) | int | 1 / 3600 |
| 12 | device | 设备别名 | text | 1 / 40 |
| 13 | region | 区域标识 | text | 1 / 32 |
| 14 | provider | 服务类型 | choice | Sandbox / Aliyun / Custom |
| 15 | clock | 时钟源 | choice | Manual / RTC / NTP |
| 16 | utc | UTC 日期时间 | utc | YYYY-MM-DDThh:mm:ssZ |
| 17 | zone | 时区偏移 (分钟) | int | -720 / 840 |
| 18 | log | 日志等级 | choice | ERROR / WARN / INFO / DEBUG |
| 19 | rate | 日志上限 (条/秒) | int | 1 / 100 |
| 20 | temp_min | 温度下限 (°C) | centi | -4000 / 12500 |
| 21 | temp_max | 温度上限 (°C) | centi | -4000 / 12500 |
| 22 | tilt | 倾角上限 (°) | centi | 500 / 9000 |
| 23 | offset | 温度偏移 (°C) | centi | -1000 / 1000 |
| 24 | humidity | 湿度偏移 (%RH) | centi | -2000 / 2000 |
| 25 | axis_x | 加速度 X 零偏 (mg) | int | -1000 / 1000 |
| 26 | axis_y | 加速度 Y 零偏 (mg) | int | -1000 / 1000 |
| 27 | axis_z | 加速度 Z 零偏 (mg) | int | -1000 / 1000 |

int 与 centi 的范围是闭区间，centi 范围为传输整数。text 长度按 UTF-8 字节，不接受控制字符、空白串或 SSID 内的分号。静态模式要求地址与网关同网段、互异且均为有效主机。温度下限必须严格小于上限。设备身份只提供虚构别名与区域，口令字段只能是布尔值。模板只允许注册表 template 白名单字段。

## 可靠性与事务

1. 单请求窗口。实板拟用 1 秒普通超时、3 秒握手超时。模拟器用故障注入替代墙钟等待，最多原样重传两次。每个新请求使用新 seq，完全相同的末帧返回缓存响应。禁止不同内容复用序号。总超时后重新握手并查 TX_STATUS。
2. 超过 192 B 的 STAGE 原始 CBOR 分成 128 B 的片段，末片可短，最多 16 片和 2048 B。PUT_PART 在帧头携带片号与片数，严格顺序。FINISH_PARTS 验证长度与整体 CRC 后一次分发 STAGE。不可分片提交。大响应 GET_CONFIG 或 PREVIEW 以 `{250:transfer,251:长度,252:CRC32C}` 返回冻结快照描述符。按总长度计算片数，GET_PART 逐片读取并核对整体 CRC。会话内只保留一份上传和一份下载，片间空闲 5 秒失效。
3. GET_CONFIG 返回基线版本。BEGIN、ROLLBACK、FACTORY_RESET 创建 STAGED 候选。普通候选允许 STAGE。VALIDATE 转 VALIDATED 并签发随机标识。PREVIEW 转 PREVIEWED。再编辑清除提交资格。ABORT 丢弃。COMMIT 要求基线未变、已预览、标识匹配。无变化不增加版本，恢复出厂例外。状态查询返回 STAGED、VALIDATED、PREVIEWED、COMMITTED 或 UNKNOWN。
4. COMMIT 原子交换进程内快照，最多记录 16 笔提交结果。相同事务及标识重复提交仅返回先前版本。丢 ACK 用相同帧重试。模拟掉电清空会话与候选，提交标记前保留旧值、标记后保留新值。重新配对后查询原事务，无记录时回读版本确认。退出整个进程则所有模拟数据重置。
5. ROLLBACK 恢复上一个快照并生成新版本。FACTORY_RESET 提交默认值并清除可回滚历史。二者均须预览、确认。TEST_NETWORK 独立于存储，只返回模拟标志。没有网络实现。

## 示例

HELLO 请求的 UTF-8 行如下，行末需追加 CR LF。完整样本见 vectors.json。向量中的会话号 7 用于固定测试，实际会话号随机分配。

```text
@CC1 Q0YBAAEAAAAAAAEAAAAAAAEAAwChAAH3SUHY
```

```text
HELLO → GET_CAPS → GET_CONFIG
BEGIN(tx, rev=0) → STAGE({11:5}) → VALIDATE → PREVIEW({11:[2,5]})
COMMIT(tx, candidate) → ACK(rev=1) → TX_STATUS(COMMITTED) → GET_CONFIG
```
