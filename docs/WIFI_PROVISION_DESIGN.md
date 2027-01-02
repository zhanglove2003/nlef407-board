# Issue #3｜NLEF407 Wi-Fi 配网设计

> 设计与实现对照。§3.1 为改造前基线，§4–9 采用当前接口；厂商部分据 opi 源码核对记录。本文未实测的编译、实板与手机互操作均 **UNTESTED**。 **仅限隔离实验**，见[安全边界](#音频与控制台安全边界)。

## 1. 目标和审查决策

用户无需重编即可为 ESP-12F 配置 2.4 GHz 网络。即使手机没有 NFC、系统不弹页、云服务离线，也要能录入、更换和恢复配置。
不改运输报警、KEY0 布防、签收权限或阿里云身份；不以手机自动入网、长期开放热点或 AP/STA 并行为前提。

|审查轮次|问题|落地决策与验收入口|
|---|---|---|
|第一轮|一碰能否直接连网？|按当前 64 B 预算否决 WSC，短记录只引导；无 NFC 走手动路径（§2、§7）。|
|第一轮|AP 接口是否等于门户？如何重进？|逐层验证 netif、地址和服务；首次自动进入，KEY1 独立重进（§3、§5）。|
|第一轮|凭据写到哪里？如何替换编译宏？|唯一配置源 AT24C02，管理器独占切网，MQTT 只等待（§6、§9）。|
|第二轮|试连断开网页、失败覆盖旧密码、云失败误判|先回 202，分三层报告，仅第一层决定提交；A/B 断电恢复（§5–6）。|
|第二轮|签收误擦、短缓冲、清空失败|单一所有者按记录类型读改验，清空失败不解锁（§7）。|
|第二轮|输入、明文日志、自动弹页兼容性|限长与限频、BSP 脱敏门禁、分阶段负例和降级验收（§8–10）。|

## 2. 容量与兼容性结论

**当前固件可操作的用户内存只有 64 B；写标准 Wi-Fi WSC NDEF 凭据实现 Android 一碰连不可行。**
这是驱动窗口，不是芯片总容量实测值。`board-workspace/specs/conflicts.md:15` 要求核实 NT3H1101/1201；ACK 不能证明型号。

设 S、P 是 SSID、密码的字节数。单条短 MIME 记录 `application/vnd.wfa.wsc`，按审查预算逐项计算：

|部分|字节|依据|
|---|---:|---|
|NDEF TLV 头|2|类型 03、短长度|
|记录头及类型名预算|28|审查口径；下文另算不预留空间的紧凑头|
|Credential 容器|4|属性类型和长度各 2 B|
|Network Index、SSID|5 + 4 + S|每个属性头 4 B，索引 1 B|
|Authentication、Encryption|6 + 6|各有 2 B 值|
|Network Key、MAC|4 + P + 10|密钥、6 B 地址及两个属性头|
|终止符|1|FE|

凭据部分为 39 + S + P；审查下界 `2 + 28 + 39 + S + P + 1 ≥ 70 B`，已超过 64 B。
精确区分预算和编码：类型名 23 B，SR=1、无 ID 时头 3 B，实际紧凑头加类型可为 26 B，而非强制 28 B。
即便去掉 2 B 余量，S≥1、P≥0 时也至少 69 B；还未计额外可选属性。禁止截断、分拆伪装为可用凭据。

|路径|定位|设备与用户操作|
|---|---|---|
|手动连接 + 浏览器|必保兜底，**UNTESTED**|看 OLED 热点名、临时口令和 AP IP，连热点并选择保持连接，手输 `http://192.168.4.1/`（以屏显实际地址为准）。|
|短 NDEF|可选引导，**UNTESTED**|服务写 `U` 记录 `nlef407://setup`（15 B；加前缀码、记录头、TLV 共 23 B，约 20 B），需有处理应用；`T` 展示热点名仅为备选，不当作自有导航。|
|Captive Portal|增强，**UNTESTED**|依赖可控 DHCP/DNS 和手机的 HTTP 探测策略；不拦截 HTTPS，不承诺自动弹页。|
|WSC|当前不可行，**UNTESTED**|将来先验证型号、CC、可写范围、锁位和系统支持，再单独评审。|

## 3. 现状证据与能力边界

### 3.1 改造前基线（下表行号为原始版本，相对 firmware/，现状见 §4–9）

|位置|现状与设计约束|
|---|---|
|`include/app_config.h:93–97`、`sensor_drv.c:283–302`|I2C1 设备 0x55，寄存器 0x01..0x04，4×16 B；长度向上取整后整页写入调用者缓冲，非整页可能越界。|
|`sensor_drv.c:305–343`|私有 `nfc_write_page` 每页 `osDelay(APP_NFC_WRITE_WAIT_MS)` 即 20 ms；清空页 0 为 `03 00 FE` 加零，页 1–3 全零。|
|`sensor_drv.c:345–381`、`sensor_drv.h:38–44`|全 64 B 子串命中就清，清空失败仍返回 1；与失败应返回负值的接口预期不符。|
|`sensor_drv.c:386–468,511–553`|PWM、灯、KEY0 已有驱动；初始化打开 I2C1，读一页探测 NFC 后初始化声光和 OLED，不证明标签可写。|
|`app_monitor.c:342–351,499–516,624–645`|非调试注入时每采样轮询签收；KEY0 长按恢复布防；50 ms 节拍、500 ms 采样，不能在此等待联网。|
|`app_monitor.h:11–14`、`sensor_drv.h:13–14,57–60`|监测任务独占阻塞外设；OLED 每行 16 列 ASCII。新任务只能投递工作。|
|`app_main.c:26–41`、`iot_mqtt.c:21–39,437–450,467–485`|监测初始化、语音、启动 MQTT、监测循环。`wifi_connect_forever` 打印 SSID，调用 `WifiStaConnect`，失败等 2 s；后续循环重连 MQTT。|
|`include/app_config.h:31–37,42–45`|旧版通过编译宏提供现场凭据，连接超时 15000 ms、KEY0 2000 ms。|

`docs/ACCEPTANCE.md:7,15–16,68–70` 的编译写入步骤将被替换；签收和 KEY0 仍是回归项。
`board-workspace/specs/board-spec.md:18,21` 列 KEY0/1/2 = PA0/PE2/PG6 和 ESP-12F。
按键低有效资料与工程 KEY0 高有效配置不一致；`APP_KEY1_PRESSED_LEVEL` 默认为低，仍需实板核验，不复用 KEY0 或复位键。

### 3.2 厂商栈（opi 源码事实，不是板上能力证明）

|出处|接口与限制|
|---|---|
|`drivers/wifi/include/esp_device.h:118,120–121`|`EspWifiGetVer`；`EspWifiStaStartScan()`、`EspWifiStaScanResults(esp_wifi_ap_info*, uint16_t num)` 最多 32 项，返回 0/-1，逐项查 `isUse`，不是返回条数。|
|同头文件 `:122–126`|`EspWifiStaConnect(char*,char*)`、`EspWifiStaDisconnect()`、`EspWifiStaGetConnectInfo(esp_sta_info*)`、`EspWifiStaIsConnect()`。|
|同头文件 `:131–134`|`EspWifiApOpen(char*,char*)`、`EspWifiApClose()`、`EspWifiApIsOpen()`、`EspWifiApGetInfo(esp_ap_info*)`。|
|`esp_usart.h`、`esp_device.c:323–342`|`EspUsartSendPacket(char *data, int len, char cmd)`；AP 只发 `SSID:%s;PWD:%s;`，cmd 0x30，50×100 ms 轮询，无模式、信道、DHCP 或 DNS 参数。|
|`esp_device.c:479–490,637–651`|AP/STA 分立 netif 且有分发，但并发 **UNTESTED**；AP DNS 写死 114.114.114.114 并非 DNS 服务，0x1A 是 STA DHCP 命令。|
|`lwip_adapter/src/eth/ethernet_app.c:108`|厂商函数 `dhcpd_start`（外部 BSP 符号） 绑定以太网，不能据此宣称 ESP AP 分配地址或有强制门户。|
|`service/S01_Net_service/wifi_ap_service.c:18–23`、`wifi_sta_service.c:21–26`|分别注册任务；`wifi_ap_app.c` 管地址、端口、链路，仅 Open 不等于启动 AP。link up 还会启动 TFTP/FTP，应关闭或隔离。|
|`wifi_sta_app.c:355–381`|`WifiStaConnect(char*,char*,uint16_t)` 直接返 0，不检查 SSID；不能作为提交依据。|
|`esp_device.c:41,51,77,110`、`wifi_sta_app.c:106,116,142,181`|存在明文打印 SSID/密码的路径；§8 设为真实凭据接入阻断项。|

整机 ninja 包含 `third_party/lwip/src/include`，可用 `<lwip/sockets.h>`；MQTTLiteOS/webclient 已用 socket，不代表门户可运行。

## 4. 模块与实现接口

均位于 `firmware/`。前四项为主机可测的纯 C 逻辑，设备相关依赖经回调注入。

|模块|实现入口|边界|
|---|---|---|
|`nfc_ndef.h/.c`|`nfc_ndef_build_setup`、`nfc_ndef_build_console`、`nfc_ndef_build_text`、`nfc_ndef_parse`|64 B 内构造、解析、分类；记录可识别不表示可覆盖。|
|`config_store.h/.c`|`cfg_store_load`、`cfg_store_save`、`cfg_store_erase`|通过 `cfg_store_io_t` 注入读写，写回调须等待编程周期结束。|
|`provisioning.h/.c`|`prov_init`、`prov_enter`、`prov_submit`、`prov_tick`、`prov_exit`|经 `prov_ops_t` 调用设备操作，状态机调用须串行。|
|`portal.h/.c`|`portal_handle`、`portal_scan_due`、`portal_set_scan_result`、`portal_dns_response`|内存处理 HTTP、扫描缓存与 DNS，按响应容量检查长度。|
|`wifi_manager.h/.c`|`wifi_mgr_init`、`wifi_mgr_connect`、`wifi_mgr_scan`、`wifi_mgr_ap_open`、`wifi_mgr_ap_ip`、`wifi_mgr_fill_prov_ops`|封装 ESP 扫描、STA/AP、地址及 EEPROM 适配。实板 **UNTESTED**。|
|`provision_service.h/.c`|`provision_service_init`、`provision_service_tick`、`provision_service_get_status`、`listen_on_ap`|仅绑定 AP 地址 TCP/80、可选 UDP/53，短超时，退出释放 socket。实板 **UNTESTED**。|

`prov_tick` 在门户工作线程运行，不能与监测任务中的 `provision_service_tick` 混同。
监测任务保持 50 ms 节拍：只读取签收提示，以非阻塞方式排队，后续节拍检查结果。门户工作线程执行配网状态机和 EEPROM 提交；签收清空、恢复导航由 worker 执行。
`sensor_drv.c:44–64` 用整笔 I²C 互斥保护 NFC 读改验，采样和签收轮询用 `bus_try_lock` 零等待，忙时跳过本轮，不在监测线程等待写页延时。

## 5. 配网状态机和可观察结果

```text
PROV_IDLE → PROV_AP_STARTING → PROV_PORTAL → PROV_TRIAL_CONNECT
   → [关联 + STA IP] → PROV_PERSIST → PROV_NFC_UPDATE → PROV_DONE → PROV_IDLE
```

|状态或动作|正常路径|失败或取消|
|---|---|---|
|`PROV_IDLE`|启动读两槽，有效则恢复 STA；无有效配置自动进入。KEY1 先松开再长按 3 s 可重进。|已有网络不可达仍保留配置；总线故障不当空白处理。|
|进入配网|暂停 MQTT，等待先前任务让出 ESP；准备会话口令和引导记录。|已有门户不再创建第二会话；无 NFC 不阻塞手动配网。|
|`PROV_AP_STARTING`|请求开启 AP，默认 5 s 内等待就绪；取得 AP IP 后绑定 HTTP 和可选 DNS。|启动超时报 `PORTAL_ERR_BUSY`；AP 链路不证明手机已获地址。|
|`PROV_PORTAL`|提供 `/scan`、`/connect`，完整发出 HTTP 202 后才执行 `prov_submit`。|非法请求原地修正，发送失败不试连。|
|`PROV_TRIAL_CONNECT`|候选只在 RAM；断开旧 STA，发起新连接，`PROV_TRIAL_TIMEOUT_MS` 默认 15000 ms。|明确认证错误才报 `PORTAL_ERR_AUTH_FAILED`，超时报 `PORTAL_ERR_CONNECT_TIMEOUT`，不能全归为密码错。|
|`PROV_PERSIST`|关联且获得非零 STA IPv4 才按 §6 保存；当前适配不另行比对回读 SSID。|保存失败以 `PORTAL_ERR_BUSY` 进入失败态，不得以 IP 非空宣称已保存。|
|`PROV_NFC_UPDATE`|按 §7 写自有控制台 URI。|`nfc_failed` 单列，不回滚网络。|
|`PROV_DONE`|给 `/status` 留有限响应窗口，随后关闭 AP 和监听，清会话，恢复 MQTT。|不能依赖 AP 在切网后仍在线，以 OLED 为确认入口。|
|`PROV_FAILED`|清试连口令，AP 仍可用时允许重新提交。|取消或硬超时强制停止，恢复旧有效 STA；若已提交则用已提交配置。|

无旧配置时，试连失败仍可在会话内手动重试；硬超时后通过 KEY1 或无配置重启重进。掉电无回包，重启按 §6 选槽。
厂商调用不一定可抢占，硬截止应停止受理新请求。实际关闭时延、AP+STA 共存均 **UNTESTED**。

### 5.1 三层成功条件

|层|证据与状态字段|处理|
|---|---|---|
|① 局域网|目标关联 + STA IP，`wifi_connected=true`、`ip` 非空|立即提交。此后网络掉线单独报告。|
|② 互联网|`wifi_mgr_internet_check` 返回 -1 表示未探测，`internet_ok=false` 含未知或离线|不判密码错，不撤销凭据；主动 DNS/互联网探测 **UNTESTED**。|
|③ 云服务|`cloud_ok` 反映 MQTT 连接，不等于应用绑定|离线单列待重试，不回滚；绑定状态须另核。|

`GET /status` 对外阶段为 `none`、`trial_connect`（含保存和 NFC）、`connected`、`failed`；`error_code` 为 `portal_err_t` 整数，0 表示无错误。
依次为初始状态、`POST /connect` 的 202、试连超时与已保存响应。`job_id` 是受理标识，不是认证凭据。

```jsonl
{"stage":"none","wifi_connected":false,"ip":"","internet_ok":false,"cloud_ok":false,"error_code":0}
{"ok":true,"stage":"trial_connect","job_id":"job_1"}
{"stage":"failed","wifi_connected":false,"ip":"","internet_ok":false,"cloud_ok":false,"error_code":3}
{"stage":"connected","wifi_connected":true,"ip":"192.168.1.23","internet_ok":false,"cloud_ok":false,"error_code":0}
```

### 5.2 F05：OLED 手动兜底（实板 **UNTESTED**）

`provision_service.h:8–19` 的 `provision_status_t` 是本地快照，`app_monitor.c:698–729` 通过 `provision_service_get_status` 读取，4×16 OLED 规则如下：

|时机|显示与操作|
|---|---|
|热点开启|显示 `ap_ssid`（最多两行）、本次会话口令 `ap_password`、实际绑定的热点地址 `ap_ip`；未就绪显示 `AP starting...`，不把 STA 地址或固定宏当成热点信息。|
|手动连接|手机按屏显信息连热点，浏览器访问 `http://<ap_ip>/`。`192.168.4.1` 只是默认示例，以实际监听地址为准。|
|获配成功|配网结束且 STA 有效时显示获配的 `ip`、WiFi 连接与云状态，清除热点口令。若提示被报警遮挡则保持待显示，报警解除后重新计时展示 5 s；断线或重进配网撤销旧提示。|

无 DHCP 时若 AP 已设为 192.168.4.1/24，引导单台手机临时设 192.168.4.2/24 并直访数字 IP，结束恢复自动获取；链路不通则阻断交付。

## 6. 唯一持久化介质与掉电一致性

使用 AT24C02（I2C1，预期 7 位 0x50，256 B），不使用文件路径。地址、焊装、独占范围、写保护和容量均 **UNTESTED**，确认前禁写。
`board-workspace/specs/board-spec.md:13–15` 另列 W25Q128（16 MB SPI Flash），当前无驱动。
`board-workspace/live/live-probe-2027-01-01.md:64` 记录 `ls /` 等失败；当前固件没有可依赖的配置文件系统，不使用 `/root/wifi.cfg`。

**2×112 B（共 224 B，留 32 B 余量），首部最后提交（last-commit header）。** 选择 2×112 而非 2×128 是为避免写满 256 B 整片；无在网旧格式设备，无迁移负担。
A 起点 0（`0x00..0x6F`），B 起点 112（`0x70..0xDF`），`0xE0..0xFF` 保留。`firmware/config_store.c:5–44,59–108` 按字节编码，不落盘原生结构体填充。

|槽内偏移（十进制）|字段|规则|
|---|---|---|
|0..3|magic|ASCII `NLCF`，与下行字段组成首个 8 B 页。|
|4、5、6..7|version、flags、保留|版本 1，flags 一字节，保留两字节写零。无额外提交页。|
|8..11|seq|小端 uint32，首写 1，变化时按旧有效序号加 1，允许回绕。|
|12..44|ssid[33]|1..32 B，含 NUL 终止空间，余字节写零。|
|45..109|pwd[65]|0..64 B，含 NUL 终止空间，余字节写零。不另存长度字段。|
|110..111|CRC16|CRC-16/CCITT-FALSE 覆盖 0..109，初值 0xFFFF、多项式 0x1021、不反射、无末异或，小端保存。|

1. `cfg_store_load` 和保存前的 `latest` 都读两槽。任一读失败返回 `CFG_ERR_IO`；两槽均无效返回 `CFG_ERR_EMPTY`，允许首次配网。
2. 校验 magic、版本、SSID 非空、两字符串终止符和 CRC。仅一槽有效则取该槽；两槽有效时，无符号差 `0 < (seqB - seqA) mod 2^32 < 2^31` 选 B，否则选 A。
3. **相同配置跳写**：`cfg_store_save` 比较最新有效槽的 ssid、pwd（仅 NUL 前有效字节）和 flags。相同即返回 `CFG_OK=0`，不写 EEPROM、不切槽、不递增落盘 seq；忽略输入 seq 及字符串填充。
4. 内容变化才写另一槽；无旧记录先写 A。目标槽仍含 `NLCF` 时先将前 4 B 写零。新镜像整体置零、填头与正文、计算 CRC。
5. 按 8 B 页逆序写偏移 104、96、…、8，最后写偏移 0 的首部，共 14 次整页写，原有效槽不动。`wifi_mgr_cfg_io_write` 按页界拆分，每页等待约 5 ms 加一个 tick。
6. 回读目标槽全部 112 B，验格式、CRC 并逐字节比较。验证失败尽力清除目标 magic；内容不符报 `CFG_ERR_VERIFY`，读写故障报 `CFG_ERR_IO`。
7. 中途掉电按有效性重选，损坏新槽回退旧槽。若首部已提交、回读前掉电，重启可能选到完整新槽，不能以未收到回包断言旧值仍生效。

跳写不回填调用方参数；上层 RAM 预估序号可能不同，落盘 seq 以 `cfg_store_load` 为准。相关主机断言见 `firmware/host_test/test_provision.c:78–137`。
标称约 1e6 次写，需核实器件；按物理页写而非逻辑提交计寿命。`cfg_store_erase` 只清两槽 magic，不是安全擦除。CRC 不加密，退役须另行授权清除和回读。

## 7. NFC 所有权和签收兼容

### 7.1 所有权判据（`firmware/sensor_drv.c:410–504`）

|记录|允许操作|
|---|---|
|空白|仅全 00、全 FF 或 `03 00 FE` 后全零可直接写导航。|
|控制台导航|服务构造 `https://<host>/console?d=<id>`，最长 48 字符，不含凭据。可信主机和端口须符合 `CONSOLE_BASE_URL`（省略显式 :80）。该 HTTPS URI 仅供手机浏览器导航，不是板端音频取流地址。|
|自有记录|只有本机服务写入且四页回读通过的镜像才保存为 `g_owned_nav`。替换已有导航时须 64 B 全等，包括主机、端口、完整本机设备 ID、终止符和尾区。|
|配网引导|`nlef407://setup` 仅在无其他自有记录时可按无身份引导识别。已有自有镜像时，原记录必须与它逐字节一致；不得仅凭 URI 前缀认领。|
|签收与外来记录|导航写入拒绝签收文本、未知或损坏记录、WSC、非零尾区、不同设备或主机的同格式 URI。冷启动丢失自有镜像后也拒绝覆盖既有控制台记录，不从标签反推本机 ID。|

### 7.2 异步签收（`sensor_drv.h:41–52`、`provision_service.h:34–38`、`app_monitor.c:403–437`）

1. 非调试、非配网且无待处理请求时，`nfc_poll_unlock()` 只读。必须是单条 NDEF Text，正文精确匹配 `APP_NFC_UNLOCK_PASSWORD` 且尾区为零。返回 1 只是提示；0 为未命中或总线忙，负值为错误。
2. `provision_service_nfc_request_signoff(now_ms)` 非阻塞排队，返回 0 表示已排队或合并，不授权解锁。worker 调 `sensor_drv_nfc_clear_record()` 重新验证签收，防止排队时被手机换签。
3. 清空并验清后由 worker 恢复导航（有配置写控制台 URI，无配置写 setup），再次检查所有权。`provision_service_nfc_signoff_result()` 单消费者读取一次：0 未完成、1 验清成功方可解锁、-1 失败不得解锁。后续导航恢复失败不撤销已验证的签收。
4. `nfc_read_user` 仅允许 1..64 B，末页用 16 B 临时页按剩余长度复制。`sensor_drv_nfc_write_record` 写前分类并复读；整笔读改验持 I²C 互斥，不只锁单次传输。
5. 先写页 0 的空 TLV `03 00 FE` 使长度无效，再写页 1..3，最后提交页 0；清空则无需重写首页。`nfc_write_page` 每页等 20 ms，完成后四页回读 `memcmp` 全 64 B，不一致报错。

## 8. HTTP 协议与安全边界

|请求|响应与限制|
|---|---|
|`GET /`|200，2–3 KB 内嵌 HTML/JS，无外链，列热点、手动输入、断网提示，禁缓存。|
|`GET /scan`|200 返回列表，硬件扫描间隔 ≥5 s，窗口内复用缓存。厂商至多 32 项，门户至多 16 项；空 SSID 跳过，隐藏网络可手填。|
|`POST /connect`|JSON 含 `ssid` 和 `password`（兼容 `pwd`），请求体 ≤2 KB；202 只表示受理。400 非法、409 忙、413 端口层拒绝超长。|
|`GET /status`|按 §5.1，绝不回显密码；旧会话不可查询。|
|可选门户探测|受限 DNS 查询解析，只为 AP 客户端构造本地 A 应答；HTTP 探测 302 到固定 AP 根地址，不反射 Host 或任意 URL。|

- SSID `1..32` B、业务网络密码 `0..64` B；业务开放网络允许空密码，不等于配置热点允许空口令。拒绝控制字符、NUL、DEL、`;`、双引号、反斜杠、非法 UTF-8 和重复字段。
- 扫描项按 JSON 上下文转义，页面用 textContent。限制头长度、读取时间和请求体；拒绝重复长度及分块请求，检查 POST 中提供的 Host、Origin 和内容类型。

### 8.1 会话和生产放行门槛（冻结要求，实板 **UNTESTED**）

- 每会话生成随机 8 位 AP 口令；`PROV_AP_PASSWORD` 非空时覆盖，空时用本次随机值，禁止以空口令启动。随机源与热点加密能力 **UNTESTED**。
- `PROV_SESSION_MAX_MS` 默认 600000 ms（`provision_service.c:32–34`，10 分钟），从本次会话开始计时，不随请求续期。不同于 `PROV_PORTAL_IDLE_MS` 空闲超时；到期强制停止门户，释放 AP，未提交时恢复旧有效 STA。
- 本地状态快照提供 `ap_ssid`、实际 `ap_ip` 和 `ap_password` 给 F05；会话结束清空，禁止通过 HTTP、MQTT、NFC 或日志暴露口令。
- **BSP 厂商 Wi-Fi 驱动明文打印凭据未解决前，不得向真实路径传业务密码、不得放行生产网络。** §3.2 所列打印点必须移除或脱敏，用虚构输入复核串口；应用层不打印和随机热点口令都不能消除该风险。
- HTTP 非端到端加密，限隔离现场；清理 RAM 候选、请求和临时响应。

## 9. MQTT 协调

1. `firmware/iot_mqtt.c:527–539` 的 `wifi_connect_forever` 不读取业务密码；检查 `provision_service_active` 和 `provision_service_connected`，通过 `provision_service_boot_connect`、`provision_service_wait_connected` 请求并等待 STA。
2. `app_monitor.c:672–696` 响应 KEY1，先设置暂停请求，等待 MQTT 让出网络。超时提示不代表允许强行切网，暂停请求仍保留。
3. `iot_mqtt.c:541–572` 在连接、发布、退避时检查许可。配网结束且 STA 就绪才重连、重订阅并立即报告快照。保留 Alink `cmd_lock_state` 等命令语义。

## 10. 实施、验收和未决项

主机用例集中在 `firmware/host_test/test_provision.c`；各阶段在 opi 用 C99、`-Wall -Wextra -Werror` 编译并运行对应测试，再用 nlef407 的 hb/ninja 整机链接；记录退出码、用例数、镜像大小与脱敏日志。

|阶段|主机测试入口与关注点|opi 编译与现场放行条件（均 **UNTESTED**）|
|---|---|---|
|1 存储与管理器|`test_store`：同配置零写、字段变化轮转、逐页中断、损坏回退、双坏|链接 EEPROM 适配与 MQTT 门禁；先核地址、独占区和 BSP 脱敏，再验证断电恢复。|
|2 扫描与试连|`test_provisioning`、`test_portal`：缓存、202、无 IP 不保存、离线不回滚|链接 ESP/netif 与 HTTP；实测 KEY1、手动门户、错密重试、硬超时与 STA 恢复。|
|3 Captive Portal|`test_portal`：DNS A、短包、302、会话过期|链接 lwIP 端口，验证 DHCP、DNS 与手机探测；不支持则关增强，保留手输 IP。|
|4 NFC 增强|`test_ndef`：短记录、容量、类型与签收分类|链接服务和监测线程，核实型号；Android/iOS、外来同格式 URI、RF 改写、验清失败、报警后补显及 50 ms 节拍回归。|

未决风险按放行顺序：EEPROM 地址/容量与日志泄露阻断真实写入；KEY1 极性、AP 地址及手动访问阻断基础交付。
AP+STA 共存、AP DHCP/DNS、Android 自动弹页、NFC 实际容量及处理应用均需独立实测；增强项失败只能降级，不得宣称支持。

## 音频与控制台安全边界

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。
