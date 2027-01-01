# 阿里云物联网平台配置记录（智能冷链运输监测仪）

> 配置时间：2026-12-28　操作方式：ego-browser 控制已登录的阿里云控制台（任务空间 `aliyun-iot-coldchain`）
> **安全约定：本文档不含任何密钥明文。** 设备三元组、AccessKey、AMQP 参数一律见 `cloud/aliyun_env.json`（已被 `cloud/.gitignore` 忽略）；示例见 `cloud/aliyun_env.example.json`。
> **当前状态：全部完成并已实测（2026-12-28 09:45）。产品 / 物模型（13 属性，已发布）/ 设备 `coldchain01` 三元组 / AMQP 消费组与订阅 / AccessKey 均已配置并写入 `cloud/aliyun_env.json`（13 个字段全部有值）。** 新建的 RAM 用户 `coldchain_backend` 已授予 `AliyunIOTFullAccess`；`cloud/aliyun_env.json` 中保存的是该用户于 09:43 新建并用 STS `GetCallerIdentity` + IoT `QueryProduct`/`QueryDeviceDetail`/`QueryThingModel`/`QueryConsumerGroupList` 实测通过的那把 AK（ID 前缀 `LTAI5t7b`、末 3 位 `E5V`）。完整值只写入 `cloud/aliyun_env.json`，本文档与保留的截图只有掩码。查看密钥请只读 `cloud/aliyun_env.json`，勿外传。

## 0. 账号与环境

| 项 | 值 |
|---|---|
| 登录账号 | 主账号 `aliyun3264765594`（RAM 默认域 `1801092678791529.onaliyun.com`） |
| 区域 regionId | `cn-shanghai`（华东2（上海）） |
| 实例 | 新版公共实例，实例 ID `iot-06z00hqfmjy48dl`（已开通，免费，非旧版公共实例）；调用 OpenAPI 与 AMQP 鉴权时需带该实例 ID |
| 控制台入口 | `https://iot.console.aliyun.com/` → 概览页公共实例卡片 → 实例详情 `/lk/vpc/instance/detail_s` |

> 说明：`iot.console.aliyun.com` 直接访问时曾跳到开通页，点“立即开通”后提示“该商品已开通，请勿重复下单”，未产生任何付费。菜单不在可访问性树中，实际通过左侧菜单坐标点击进入各页面；直接 `goto` 子页面会丢失实例上下文，必须从实例详情页点菜单进入。

## 1. 产品

| 项 | 值 |
|---|---|
| 产品名称 | 智能冷链运输监测仪 |
| ProductKey | `k1i59vmknRQ`（脱敏可写 `k1i5****nRQ`） |
| 品类 | 自定义品类 |
| 节点类型 | 直连设备 |
| 联网方式 | 其他（硬件经 WiFi/以太网模组接入，拿不准故选“其他”） |
| 数据格式 | ICA 标准物模型（Alink JSON） |
| 创建时间 | 2026/12/28 09:15:19 |
| 产品状态 | 开发中（未点“发布”商品化上线，物模型已发布即可用；无同名产品，未复用旧产品） |

操作路径：物联网平台控制台 → 设备管理 → 产品 → 创建产品；既有产品 `NewSnow`（网关）与 `Esp8266_Snow`（设备）与本项目无关，未改动。
截图：`cloud/screenshots/02-iot-summary.png`、`03-create-product.png`、`03b-create-product-dropdown.png`。

## 2. 物模型（13 个属性，已发布上线）

操作路径：产品 `智能冷链运输监测仪` → 功能定义 → 编辑草稿（`/product/productDetail/k1i59vmknRQ/func/definition/edit`）→ **快速导入**（上传 TSL JSON）→ 校验成功 → 确认 → **发布上线**（勾选“确认已查看当前版本与线上版本的比对结果”）→ 确定。

- 发布结果：`版本发布成功！当前线上版本：1798420914035（2026/12/28 09:21:54）`
- 快速导入 TSL 的 `schema` 必须为 `https://iotx-tsl.oss-ap-southeast-1.aliyuncs.com/schema.json`（写 `https://iot.aliyun.com/schema/tsl/1.0` 会报“TSL中schema无效”）；`profile.version` 为 `"1.0"`，每个 property 内不带宽 `productKey`。
- 导出：功能定义页 → “物模型 TSL” → “导出模型文件” → 下载 `model.zip` → 解压得 `默认模块.json` → 复制为 `cloud/thing_model.json`（15155 字节，含 13 个 properties + 系统 events/services）。

| 方向 | 标识符 | 类型 | 范围 / 说明 | 读写权限 |
|---|---|---|---|---|
| 上报 | `temp_raw` | double | -40~125 ℃，步长 0.1 | 只读 r |
| 上报 | `temp_filtered` | double | -40~125 ℃，步长 0.1 | 只读 r |
| 上报 | `humidity` | double | 0~100 % | 只读 r |
| 上报 | `tilt_angle` | double | 0~180 ° | 只读 r |
| 上报 | `accel_g` | double | 0~16 g，步长 0.001 | 只读 r |
| 上报 | `lock_state` | int | 0~2（0=ARMED 1=ALARM 2=UNLOCKED） | 只读 r |
| 上报 | `alarm_type` | int | 0~4（0=无 1=温度 2=湿度 3=倾倒 4=撞击） | 只读 r |
| 上报 | `buzzer_on` | int | 0~1 | 只读 r |
| 下发 | `cmd_lock_state` | int | 0~2（0=重新布防 2=远程解锁） | 读写 rw |
| 下发 | `cmd_buzzer` | int | 0~1（0=消音 1=测试鸣叫） | 读写 rw |
| 下发 | `temp_max` | double | -40~125 ℃，默认 30.0 | 读写 rw |
| 下发 | `temp_min` | double | -40~125 ℃，默认 2.0 | 读写 rw |
| 下发 | `tilt_max` | double | 0~180 °，默认 35.0 | 读写 rw |

截图：`04-import-state.png`、`05-tsl-view.png`、`06-draft-list.png`、`07-publish-dialog.png`、`07b-publish-dialog-checked.png`、`08-after-publish.png`、`09-tsl-dialog.png`。

## 3. 设备与三元组

| 项 | 值 |
|---|---|
| DeviceName | `coldchain01`（备注名 `智能冷链监测仪01`；备注不支持 `-`，故用下划线/中文） |
| ProductKey | `k1i59vmknRQ` |
| 地域 | 华东2（上海） `cn-shanghai` |
| 认证方式 | 设备密钥 |
| 创建时间 | 2026/12/28 09:24:17 |
| 初始状态 | 未激活（设备首次以三元组连上 MQTT 后自动变在线） |
| 设备详情 URL | `https://iot.console.aliyun.com/devices/k1i59vmknRQ/coldchain01/1` |

- 操作路径：设备管理 → 设备 → 添加设备 → 选产品“智能冷链运输监测仪” → DeviceName `coldchain01` → 确定。
- **三元组（ProductKey / DeviceName / DeviceSecret）已写入 `cloud/aliyun_env.json`**，此处不展示；`tools/gen_device_config.py` 读取该文件生成 `firmware/device_triples.h`。
- 含明文 DeviceSecret 的临时截图已删除，保留的 `13-device-detail.png` 为掩码状态。
- 截图：`10-devices.png`、`11-add-device-dialog.png`、`11b-add-device-filled.png`、`12-after-add-device.png`、`13-device-detail.png`。

## 4. AMQP 服务端订阅

| 项 | 值 |
|---|---|
| 消费组名称 | `coldchain_sub` |
| consumerGroupId | `dIe9a6neAkNgNpVlNYb6000100`（创建时间 2026/12/28 09:27:43） |
| 订阅产品 | 智能冷链运输监测仪（`k1i59vmknRQ`） |
| 订阅类型 | AMQP（固定） |
| 推送消息类型 | **设备上报消息**、**设备状态变化通知**（共 8 个可选项，按需勾选这两项；创建时间 2026/12/28 09:29:34） |
| 订阅维度 | 产品维度：对应设备 Topic `/sys/{pk}/{dn}/thing/event/property/post`（属性上报）及 `/sys/{pk}/{dn}/thing/event/property/post_reply`、设备上下线状态等设备上报消息 |
| AMQP 接入域名 amqpHost | `iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com` |
| amqpPort | `5671`（Java/.NET/Python2.7/Node/Go SDK 用 5671；Python3/PHP 官方 SDK 文档标 61614，若 Python3 库连 5671 失败可改试 61614） |
| clientId | `coldchain_backend_01`（唯一即可，≤64 字符） |
| queueName | 填为与 `consumerGroupId` 相同（后端 `aliyun_iot.py` 把 `queueName` 作为 AMQP Receiver 地址，留空时回退 `consumerGroupId`） |

**关于接入域名**：消费组详情页未直接展示接入域名。按阿里云官方文档“新版公共实例 AMQP 接入域名格式 `iot-<实例ID>.amqp.iothub.aliyuncs.com`”，由本实例 ID `iot-06z00hqfmjy48dl` 推导为 `iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com`；已在本机验证 DNS 可解析（`Resolve-DnsName` 成功，解析到代理 fake-ip 198.18.3.55）且 TCP 5671 可连通（`Test-NetConnection` 返回 `TcpTestSucceeded=True`）。**AMQP 真实登录尚未实连验证**（本机 Python 未安装 qpid-proton）。

> **后端接入待核对（重要）**：按阿里云官方文档《配置 AMQP 客户端接收物联网平台转发的设备消息》，当前主账号直接授权的 RAM 用户接入时：
> - `userName = clientId|iotInstanceId=${iotInstanceId},authMode=aksign,signMethod=hmacsha1,consumerGroupId=${consumerGroupId},authId=${accessKey},timestamp=${ms}|`（新版公共实例有 ID，`iotInstanceId` 必传）；
> - 待签名串为 `authId=${accessKey}&timestamp=${ms}`，再做 HMAC-SHA1+Base64（不是只对 timestamp 签名）。
>
> 而 `server/aliyun_iot.py` 的 `build_auth()` 目前未携带 `iotInstanceId`，且只对 `timestamp` 做 HMAC。真实接入 AMQP 前需按官方 Python SDK 示例修正这两处（或直接换用官方 SDK），否则可能出现鉴权失败。本次仅做云端配置，未改后端代码。

操作路径：实例详情 `/lk/vpc/instance/detail_s` → 左侧“消息转发 → 服务端订阅” → 消费组列表 → 创建消费组 → 名称 `coldchain_sub` → 消费组详情 → “订阅产品”标签 → 创建订阅 → 产品“智能冷链运输监测仪”、订阅类型 AMQP、消费组 `coldchain_sub`、推送消息类型勾选“设备上报消息”“设备状态变化通知” → 确定。
> 注意：必须从实例详情页左侧菜单进入服务端订阅；直接输入 URL `/lk/serviceSub/list` 会丢失实例上下文，看到的是默认公共上下文的数据（曾出现另一个消费组），不是本实例。

截图：`15-server-subscribe.png`、`16-consumer-groups.png`、`17-create-consumer-group.png`、`18-consumer-group-created.png`、`19-consumer-group-detail.png`、`20-consumer-group-basicinfo.png`、`21-subscribed-products.png`、`22-create-subscription.png`、`23-msg-types.png`、`24-subscription-filled.png`、`24b-subscription-created.png`、`25-subscription-edit.png`、`25b-subscription-edit.png`、`27-subscription-context.png`、`28-consumer-group-view.png`、`29-instance-detail.png`、`26-subscription-list.png`（错误上下文对照）。

## 5. AccessKey（**已完成**）

后端调用 `SetDeviceProperty` / `GetDeviceProperty` 等阿里云 IoT OpenAPI 需要 AccessKey ID / AccessKey Secret。

- 选择方案：不查看/不动主账号既有 AccessKey，新建最小权限 RAM 用户 `coldchain_backend`（显示名称“冷链监测后端服务”，创建时间 2026-12-28 09:37:45），仅勾选“使用永久 AccessKey 访问”（不勾选控制台登录，未绑定手机/邮箱 MFA）。
- **已授予权限**：RAM 控制台 → 用户 → `coldchain_backend` → 新增授权 → 系统策略 `AliyunIOTFullAccess`（注意控制台实际拼写是 `IOT` 全大写，策略说明“管理物联网平台（IoT）的权限”）→ 确认新增授权。控制台回执：“已执行 1 / 1 个权限策略绑定操作，其中 1 个成功，0 个失败”。截图 `40-ram-grant-result.png`。
- 经过：
  1. 首次由脚本在 RAM 创建用户页填写登录名 `coldchain_backend` + 显示名“冷链监测后端服务”并勾选“使用永久 AccessKey 访问”；提交前出现 AccessKey 风险确认（“我确认必须创建 AccessKey”）。
  2. 任务空间短暂被用户接管期间，RAM 用户创建成功（09:37:45，用户 ID `204991298421865200`），控制台据此生成第 1 把 AccessKey（ID 末 3 位 `9Rj`）；随后又在“授权”中为该用户绑定系统策略 `AliyunIOTFullAccess`（回执“已执行 1 / 1 个权限策略绑定操作，其中 1 个成功，0 个失败”，截图 `40-ram-grant-result.png`）。
  3. 交还任务空间后，因第 1 把 AK 的 Secret 无法回看，脚本在用户详情 → 凭证管理 → “创建 AccessKey” → 场景选“本地开发环境中使用”→ 勾选“我确认必须创建 AccessKey” → “继续创建”，在“保存 AccessKey”弹窗（仅展示一次）中由页面 DOM 读取第 2 把 AccessKey ID 与 Secret，直接写入 `cloud/aliyun_env.json`（未在终端/文档输出明文；含明文 Secret 的成功弹窗截图已删除）。
  4. 最终 `cloud/aliyun_env.json` 保存的是第 2 把 AK（ID 前缀 `LTAI5t7b`、末 3 位 `E5V`，24 位；Secret 30 位）。RAM 用户 `coldchain_backend` 下现有 2 把启用中的 AccessKey（上限 2 把）：`…9Rj`（09:37:45）与 `…E5V`（09:43，当前使用）。**建议在 RAM 控制台把不再使用的 `…9Rj` 禁用或删除**，只保留 `aliyun_env.json` 里这把。
- **实测验证（当前 AK/SK）**：
  - STS `GetCallerIdentity`：`AccountId=1801092678791529`、`UserId=204991298421865200`、`Arn=acs:ram::1801092678791529:user/coldchain_backend`、`IdentityType=RAMUser`。
  - IoT `QueryProduct`（带 `IotInstanceId=iot-06z00hqfmjy48dl`）：`Success=true`，产品名“智能冷链运输监测仪”，`NodeType=0`、`DataFormat=1`、`NetType=8`。
  - IoT `QueryDeviceDetail`：`Success=true`，`DeviceName=coldchain01`、`Status=UNACTIVE`、`Region=cn-shanghai`、备注 `智能冷链监测仪01`。
  - IoT `QueryThingModel`：`Success=true`，13 个属性（前 8 个 `rwFlag=READ_ONLY`，后 5 个 `READ_WRITE`）与数据类型全部正确。
  - IoT `QueryConsumerGroupList`：`Success=true`，含 `coldchain_sub`（`dIe9a6neAkNgNpVlNYb6000100`），另有旧 `amqp_forwarder_group`、`DEFAULT_GROUP` 未改动。
  - 说明：新版公共实例调用 OpenAPI 时必须显式传 `IotInstanceId=iot-06z00hqfmjy48dl`，否则 `QueryProduct` 报 `iot.prod.NotExistedProduct`；`cloud/aliyun_env.json` 已填该字段，后端 `build_set_device_property_request` 会自动附带。
- **切勿**把密钥写入本文档、截图、前端或聊天记录。`AliyunIOTFullAccess` 是系统策略，权限较宽（含设备管理、物模型等）；若需最小权限，可后续在 RAM 换成仅允许 `iot:sub`（AMQP 服务端订阅）、`iot:SetDeviceProperty`、`iot:GetDeviceProperty`、`iot:QueryDevicePropertyData` 等的自定义策略，答辩演示环境用系统策略即可。
- 截图：`30-ram-users.png`、`31-ram-create-user.png`、`32-ram-create-user-filled.png`、`36-ak-created-result.png`（仅掩码）、`38-ram-grant-dialog.png`、`39-ram-policy-search.png`、`40-ram-grant-result.png`、`37-ram-user-detail.png`、`38-ram-user-credentials.png`、`39-ram-create-ak.png`（新建确认弹窗，无密钥）。含明文密钥的临时文件（包括新建成功弹窗截图与 `_ego/` 原始页面文本）已删除，未保留。

## 6. `cloud/aliyun_env.json` 字段状态

| 字段 | 状态 | 说明 |
|---|---|---|
| `productKey` | 已填 | 产品 key |
| `deviceName` | 已填 | `coldchain01` |
| `deviceSecret` | 已填 | 设备密钥（仅存在 JSON 中） |
| `regionId` | 已填 | `cn-shanghai` |
| `iotInstanceId` | 已填 | `iot-06z00hqfmjy48dl`（新版公共实例） |
| `amqpHost` | 已填 | 按实例 ID 推导并 DNS/TCP 验证 |
| `amqpPort` | 已填 | 5671（数字） |
| `consumerGroupId` | 已填 | `dIe9a6neAkNgNpVlNYb6000100`（`coldchain_sub` 消费组 ID） |
| `clientId` | 已填 | `coldchain_backend_01` |
| `queueName` | 已填 | 同 `consumerGroupId`（AMQP 1.0 无独立 queueName，占位） |
| `accessKeyId` | 已填 | RAM 用户 `coldchain_backend` 的第 2 把 AK（`LTAI5t7b…E5V`，24 位，09:43 新建并实测通过） |
| `accessKeySecret` | 已填 | 对应 Secret（30 位，仅存在 JSON 中） |
| `uid` | 已填 | `1801092678791529` |

> 后端容错：`accessKeyId`/`accessKeySecret` 为空时无法调云端下发，应回退到 `SIMULATOR=1` 本地模拟并在 `/api/health` 体现 `simulator:true`。

## 7. 答辩演示路径

1. **看设备在线**：`https://iot.console.aliyun.com/` → 公共实例 → 设备管理 → 设备 → 产品“智能冷链运输监测仪” → 点设备 `coldchain01`（或直接打开 `https://iot.console.aliyun.com/devices/k1i59vmknRQ/coldchain01/1`）→ “设备信息”页查看“状态”由“未激活”变为“在线”，可看最近上报时间/最后上线时间。
2. **看物模型数据刷新**：设备详情页 → “物模型数据”标签（有“运行状态/属性上报”视图），可看到 `temp_raw`、`temp_filtered`、`humidity`、`tilt_angle`、`accel_g`、`lock_state`、`alarm_type`、`buzzer_on` 的实时值及上报时间；点“查看数据”可按时间范围看历史。
3. **在线调试下发**：设备详情页 → “在线调试/设备模拟”或产品“功能定义”里对应属性行的“在线调试”，选择 `cmd_buzzer`/`cmd_lock_state`/`temp_max` 等 rw 属性下发，观察设备端蜂鸣器/布防状态及后端 `/api/health`、`/api/alarms`。
4. **看消息转发**：实例详情 → 消息转发 → 服务端订阅 → 消费组 `coldchain_sub` → 订阅产品中可见“设备上报消息 + 设备状态变化通知”；后端 AMQP 连接成功后 `/api/health` 的 `amqp_connected:true`。

## 8. 可以复现的校验（不输出密钥）

```powershell
# 字段是否齐全（只打印 SET/EMPTY，不打印值）
$j = Get-Content 'E:\Aiproject\鸿蒙单片机\cloud\aliyun_env.json' -Raw | ConvertFrom-Json
$j.PSObject.Properties | ForEach-Object { $_.Name + '=' + $(if ([string]::IsNullOrEmpty([string]$_.Value)) {'EMPTY'} else {'SET'}) }

# 物模型 13 个属性核对
$t = Get-Content 'E:\Aiproject\鸿蒙单片机\cloud\thing_model.json' -Raw | ConvertFrom-Json
$t.properties | ForEach-Object { $_.identifier + ' ' + $_.accessMode + ' ' + $_.dataSpecs.dataType }
```