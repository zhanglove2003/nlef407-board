# 固件第三轮复审：MQTT 终态、过载回执与 AP 收尾

`tree-8ce8d93ad0107eeb / fw-impl / task-34`。复审结论：**11 个 P0 已通过；有 3 个 P1 边界，不能据此宣称实机放行。**

判定口径：有合法应用 ID 的新命令才核验同 ID 的设备终态；平台回复以能识别外层 id、同一连接代次及发布成功为前提。拒收容量不是无损背压；AP 关闭超时应进入显式失败状态并继续保有无线资源，不得假报已关。

## 本轮返工

| 项 | 结论 | 依据（文件:行号） | 反例尝试与结果 |
|---|---|---|---|
| P0-1 业务值与信封分离 | PASS | [iot_mqtt.c:303–365](../firmware/iot_mqtt.c#L303-L365)、[iot_mqtt.c:393–465](../firmware/iot_mqtt.c#L393-L465)、[iot_mqtt.c:554–567](../firmware/iot_mqtt.c#L554-L567)、[app_monitor.c:151–184](../firmware/app_monitor.c#L151-L184)、[app_monitor.c:644–667](../firmware/app_monitor.c#L644-L667) | 桩用原回调、decode、dispatch、队列、execute、mirror。22 个不同有效 cmd_id 均平台 200，实际取出请求并取得原 ID 的设备 rejected。若队列已满或会话失效，不属于已交监测任务。 |
| P0-1 七类及混合命令 | PASS | [app_monitor.c:490–515](../firmware/app_monitor.c#L490-L515)、[cmd_meta.c:34–62](../firmware/cmd_meta.c#L34-L62)、[cmd_meta.c:138–152](../firmware/cmd_meta.c#L138-L152)、[audio_service.h:18–21](../firmware/audio_service.h#L18-L21) | 实测锁值 1、温上限 130、音量 101、音乐 7、TTL=0 加 LED、STOP 加 LED → (2,2)；PLAY 缺曲目、非法字符或 33 字节曲目 → (2,7)。音乐加合法音量是允许的组合，不应误杀。 |
| P0-1 曲目不可截断 | PASS | [iot_mqtt.c:305–319](../firmware/iot_mqtt.c#L305-L319)、[cmd_meta.h:13](../firmware/cmd_meta.h#L13)、[cmd_meta.h:84–85](../firmware/cmd_meta.h#L84-L85)、[app_monitor.c:510–514](../firmware/app_monitor.c#L510-L514) | 33 字节前 32 字节全部合法，取出的是保留非法标记 `.`，不是有效前缀。缺曲目和无效曲目均未调用播放。 |
| P0-1 类型、符号与范围 | PASS | [iot_mqtt.c:269–301](../firmware/iot_mqtt.c#L269-L301)、[iot_mqtt.c:321–364](../firmware/iot_mqtt.c#L321-L364)、[cmd_meta.h:67–86](../firmware/cmd_meta.h#L67-L86)、[app_monitor.c:499–507](../firmware/app_monitor.c#L499-L507) | 实测字符串 abc、布尔、null、对象、整数位置小数、负数、INT32_MIN、4294967296、负版本及 2147483648 均 (2,2)。负 TTL 取出 UINT32_MAX，在强转前由大于 INT32_MAX 短路。温度允许范围内负数，不是一律拒绝。 |
| P0-1 浮点与语法 | PASS | [iot_mqtt.c:321–336](../firmware/iot_mqtt.c#L321-L336)、[iot_mqtt.c:431–463](../firmware/iot_mqtt.c#L431-L463)、[cmd_meta.c:54–62](../firmware/cmd_meta.c#L54-L62) | 实测 1e999 和字符串 NaN 走 1e9 哨兵 → (2,2)；裸 NaN、Infinity 不是 JSON 数字，外层 id 在先时回 400。未观察到非法值变成有效零值。 |
| P0-1 平台拒绝 | PASS | [iot_mqtt.c:200–228](../firmware/iot_mqtt.c#L200-L228)、[iot_mqtt.c:305–314](../firmware/iot_mqtt.c#L305-L314)、[iot_mqtt.c:445–465](../firmware/iot_mqtt.c#L445-L465)、[cmd_meta.c:132–136](../firmware/cmd_meta.c#L132-L136) | 已解析 id 下 12 个拒收样本全部 400、队列为空：非法/过长/null cmd_id，缺 params，语法中断，仅元数据，两种非 JSON 数，retained，内嵌 NUL，800/1100 B。未提供 cmd_id 与提供非法 cmd_id 是不同路径，见 P1-A。 |
| P0-1 去重 | PASS | [cmd_meta.h:15–16](../firmware/cmd_meta.h#L15-L16)、[cmd_meta.c:82–118](../firmware/cmd_meta.c#L82-L118)、[app_monitor.c:644–657](../firmware/app_monitor.c#L644-L657)、[app_monitor.c:284–292](../firmware/app_monitor.c#L284-L292) | 同 ID 再次执行验证：FIFO 原首条 (2,2) 不变，确认后才取出 duplicate=5。窗口 30 s/8 条，另判待播 ID；先去重，再值校验，再过期与版本检查。 |
| P0-4 5/12 帧突发 | PASS | [iot_mqtt.c:55–73](../firmware/iot_mqtt.c#L55-L73)、[iot_mqtt.c:200–228](../firmware/iot_mqtt.c#L200-L228)、[iot_mqtt.c:529–568](../firmware/iot_mqtt.c#L529-L568) | 暂停消费，交替字符串/数字外层 id，嵌套同名 id，params 无动作，确保全部应 400。实测 5→5、12→12，逐帧比较完整回复，ID 集合、类型及次序都符合。有效命令前四帧不应被强制 400。 |
| P0-4 过载扫描 | PASS | [iot_mqtt.c:132–198](../firmware/iot_mqtt.c#L132-L198)、[iot_mqtt.c:206–217](../firmware/iot_mqtt.c#L206-L217) | 只读 payload 的前 min(payloadlen,1024) 字节，跳过引号、转义和嵌套值，不从满 RX 槽借存储。含引号 48 B 的 id 边界通过，缩短输入逐长度均拒绝；嵌套无顶层、残缺转义、49 B、前导零、空串、负号六例仅 dropped。整封畸形与畸形 ID 有别，见 P1-B。 |
| P0-4 回绕与陈旧代次 | PASS | [iot_mqtt.c:88–89](../firmware/iot_mqtt.c#L88-L89)、[iot_mqtt.c:203–227](../firmware/iot_mqtt.c#L203-L227)、[iot_mqtt.c:545–567](../firmware/iot_mqtt.c#L545-L567)、[iot_mqtt.c:656–672](../firmware/iot_mqtt.c#L656-L672) | 两队列以 UINT_MAX−1 起步跨回绕，12/12 精确匹配；入队后换 epoch，两队列全部释放且零旧回复。每拍先拒收快照最多 8、再普通 1；不是跨队列全局 FIFO。先写槽再 release 发布，acquire 取索引，单生产者/单消费者成立才有效。 |
| P0-4 饱和与 RAM | PASS | [iot_mqtt.c:57–74](../firmware/iot_mqtt.c#L57-L74)、[iot_mqtt.c:207–217](../firmware/iot_mqtt.c#L207-L217)、[iot_mqtt.c:536–553](../firmware/iot_mqtt.c#L536-L553) | 13 帧→12 条 400、1 dropped，不覆盖队列；5 s 交换计数。ARM nm：g_rx=4144 B 未变；g_reject=448 B，两个索引各 4 B，合计 +456 B。iot_mqtt.o 的 BSS 7496→7952 B。 |
| P0-10 拆除无界循环 | PASS | [provision_service.c:758–803](../firmware/provision_service.c#L758-L803)、[provision_service.c:807–824](../firmware/provision_service.c#L807-L824)、[provision_service.c:843–858](../firmware/provision_service.c#L843-L858)、[provisioning.c:87–104](../firmware/provisioning.c#L87-L104) | 不再循环等待 prov_exit；每次调度仅试一次，忙则 osDelay(100) 后返回。1 kHz 假时钟下连续 320 次忙，前 250 次未告警，第 251 次检查到 25 s，active=1/stage=7/error=6，告警共一次，不带格式参数。100 次仅 10 s，不应提前失败。 |
| P0-10 会话截止与清理 | PASS | [provision_service.c:77–105](../firmware/provision_service.c#L77-L105)、[provision_service.c:345–378](../firmware/provision_service.c#L345-L378)、[provision_service.c:697–711](../firmware/provision_service.c#L697-L711)、[provision_service.c:788–802](../firmware/provision_service.c#L788-L802) | 模拟时钟跨回绕，硬上限 600000 ms 不随请求延长，撤销 running、标记 timed_out；交接时清门户、AP 地址、状态及状态机 AP 口令和 trial_pwd。25 s 从 close_start 起，不是整次会话的最坏用时。 |
| P0-10 保留无线所有权 | PASS | [provision_service.c:417–432](../firmware/provision_service.c#L417-L432)、[provision_service.c:800–838](../firmware/provision_service.c#L800-L838)、[wifi_manager.c:219–242](../firmware/wifi_manager.c#L219-L242)、[wifi_manager.c:267–271](../firmware/wifi_manager.c#L267-L271) | 收尾前清 boot_running/retry_pending，实测忙 320 次无置位、无断 STA、无恢复调用。active 拒绝 boot_connect。CLOSE 在途不重复派发，忙时不并开 STA；767 行断 STA 是进入 AP 前而非收尾期间。 |
| P0-10 释放后恢复 | PASS | [provision_service.c:824–838](../firmware/provision_service.c#L824-L838)、[provision_service.c:843–868](../firmware/provision_service.c#L843-L868)、[provision_service.c:189–221](../firmware/provision_service.c#L189-L221) | 模拟恢复成功后 active=0：未提交有旧配置置 boot_running，已提交在线不重连，无配置超时置一次 retry_pending。signoff_pending 优先于 closing；活动时拒绝新签收，boot 作业必须等释放后才可派发，属互斥非饥饿。 |
| P0-10 stop 上限 | PASS | [provision_service.c:43](../firmware/provision_service.c#L43)、[provision_service.c:74–82](../firmware/provision_service.c#L74-L82)、[provision_service.c:870–887](../firmware/provision_service.c#L870-L887)、[include/app_config.h:43](../firmware/include/app_config.h#L43) | teardown 持续挂起时模拟 stop 在 25000 ms 返回且仍 active，未强制释放。20 tick 一次检查；依赖互斥锁可获得、时钟推进及调度正常。延迟恢复在 stop 后仍可能发生，见 P1-C。 |

## 前轮通过项回归

| 项 | 结论 | 依据（文件:行号） | 反例尝试与结果 |
|---|---|---|---|
| P0-2 幂等版本 | PASS | [app_monitor.c:571–613](../firmware/app_monitor.c#L571-L613)、[app_monitor.c:625–640](../firmware/app_monitor.c#L625-L640)、[device_ctrl.c:66–92](../firmware/device_ctrl.c#L66-L92) | 同值 LED 续租，仅所有者或截止时间改变不触发版本号；重复静音未变不增版。实际输出、手动态、阈值与音量变化才计入；成功开播单独处理。 |
| P0-3 真实采样 | PASS | [app_monitor.c:269–293](../firmware/app_monitor.c#L269-L293)、[app_monitor.c:425–462](../firmware/app_monitor.c#L425-L462)、[app_monitor.c:829–856](../firmware/app_monitor.c#L829-L856) | debug 注入或温度无效不挂新样本。桩中同一拍有真实样本和终态，先取回执不含温度/加速度键，确认后才取到样本；重连 resync 清 pending。 |
| P0-5 快照原子性 | PASS | [app_monitor.c:189–233](../firmware/app_monitor.c#L189-L233)、[iot_mqtt.c:520–526](../firmware/iot_mqtt.c#L520-L526)、[iot_mqtt.c:689–705](../firmware/iot_mqtt.c#L689-L705) | 桩取旧状态后产生新报警和新样本，再确认旧帧，两个新标志均保留。事件按 ticket，状态按 generation，样本按 sample_id，在同锁内比较；publish 失败不提前确认。 |
| P0-6 播放失败及 TTL | PASS | [app_monitor.c:530–569](../firmware/app_monitor.c#L530-L569)、[app_monitor.c:588–594](../firmware/app_monitor.c#L588-L594)、[app_monitor.c:625–640](../firmware/app_monitor.c#L625-L640)、[audio_service.c:493–518](../firmware/audio_service.c#L493-L518) | PLAY 预缓冲不给目标音量，失败/过期不污染旧音量；匹配曲目且已 PLAYING 在过期判断前 applied，单独调音量可取消旧待播值。依据观察到的状态，不是 DMA 时间戳。 |
| P0-7 OLED 状态 | PASS | [provision_service.h:8–19](../firmware/provision_service.h#L8-L19)、[provision_service.c:328–367](../firmware/provision_service.c#L328-L367)、[provision_service.c:716–744](../firmware/provision_service.c#L716-L744)、[app_monitor.c:710–740](../firmware/app_monitor.c#L710-L740) | AP 状态取会话口令和监听成功的 AP IP，非 STA IP。查询失败时尝试默认地址，绑定失败不发布；空地址显示等待。报警遮挡后重新计 5 s。 |
| P0-8 NFC 身份 | PASS | [sensor_drv.c:384–407](../firmware/sensor_drv.c#L384-L407)、[sensor_drv.c:410–503](../firmware/sensor_drv.c#L410-L503)、[provision_service.c:121–168](../firmware/provision_service.c#L121-L168) | 同主机异 ID 或尾部污染无法匹配上次完整镜像；冷启动无镜像不认领已有 console。新候选仅校验格式和主机，设备 ID 依赖唯一生产调用者生成；不是驱动独立校验候选身份。 |
| P0-9 签收互斥与异步 | PASS | [sensor_drv.c:48–69](../firmware/sensor_drv.c#L48-L69)、[sensor_drv.c:514–541](../firmware/sensor_drv.c#L514-L541)、[provision_service.c:189–221](../firmware/provision_service.c#L189-L221)、[app_monitor.c:415–448](../firmware/app_monitor.c#L415-L448) | 监测读取及请求/取结果均用 try-lock，worker 清前重新读、整区复核，bus_lock 覆盖清页和验清。换卡失败不解锁，结果一次消费且只认 1。该锁不覆盖独立配置 EEPROM 句柄。 |
| P0-11 跳写 | PASS | [config_store.c:6–26](../firmware/config_store.c#L6-L26)、[config_store.c:35–44](../firmware/config_store.c#L35-L44)、[config_store.c:59–98](../firmware/config_store.c#L59-L98)、[host_test/test_provision.c:84–135](../firmware/host_test/test_provision.c#L84-L135) | 2×112 B，CRC 覆盖前 110 B，失效旧目标后从末页写到首部。相同 SSID、口令、flags 直接 0，不比较输入 seq/填充。RAM 预估 seq 可与落盘不一致，不用于下次选槽。 |
| 前轮 P1-1 退出 | PASS | [iot_mqtt.c:40–48](../firmware/iot_mqtt.c#L40-L48)、[iot_mqtt.c:656–672](../firmware/iot_mqtt.c#L656-L672)、[iot_mqtt.c:747–758](../firmware/iot_mqtt.c#L747-L758)、[app_main.c:59–68](../firmware/app_main.c#L59-L68) | 清理等待 1 s、外部等待 2 s；仍在运行则保留依赖，不强杀。单个厂商阻塞调用不由条件循环中断。 |
| 前轮 P1-2 倾角注入 | PASS | [app_monitor.c:387–411](../firmware/app_monitor.c#L387-L411)、[include/app_config.h:100–103](../firmware/include/app_config.h#L100-L103) | phase 5 的 ay≈0.866、az=0.5 对应 60°，20 样本超过默认 35°/3 次；不保证盖过更高优先级锁存。 |
| 前轮 P1-3 无配置退出 | PASS | [provision_service.c:370–378](../firmware/provision_service.c#L370-L378)、[provision_service.c:824–838](../firmware/provision_service.c#L824-L838)、[provision_service.c:870–887](../firmware/provision_service.c#L870-L887) | 未提交、未保存配置、非主动 stop 且已超时，释放后允许一次 5 s 延时重开；下一次 begin_locked 的 allow_retry 为 0。 |
| 配置与构建清单 | PASS | [include/app_config.h:24–30](../firmware/include/app_config.h#L24-L30)、[include/app_config.h:43–62](../firmware/include/app_config.h#L43-L62)、[include/app_config.h:136–140](../firmware/include/app_config.h#L136-L140)、[include/app_config.h:156–170](../firmware/include/app_config.h#L156-L170)、[BUILD.gn:9–31](../firmware/BUILD.gn#L9-L31) | MQTT 栈 4096、命令/回执深度 4/8，AP 默认无固定口令；KEY0、KEY1 分立，KEY1=66/低有效/3 s，风扇缺省关闭。GN 中 23 个不同 .c 均存在。 |
| 公开声明/定义 | PASS | [app_monitor.h:73–117](../firmware/app_monitor.h#L73-L117)、[provision_service.h:22–38](../firmware/provision_service.h#L22-L38)、[sensor_drv.h:27–70](../firmware/sensor_drv.h#L27-L70)、[app_monitor.c:130–140](../firmware/app_monitor.c#L130-L140)、[iot_mqtt.c:480–483](../firmware/iot_mqtt.c#L480-L483) | 原型提取、对应源码非 static 定义和 ARM nm 交叉比对，22/22、14/14、20/20 均命中。合并对象 61 个全局 T，另有 138 个 U；不等价于整机链接。 |
| 新增边界与调度 | PASS | [iot_mqtt.c:134–227](../firmware/iot_mqtt.c#L134-L227)、[iot_mqtt.c:536–568](../firmware/iot_mqtt.c#L536-L568)、[provision_service.c:788–858](../firmware/provision_service.c#L788-L858)、[wifi_manager.c:219–242](../firmware/wifi_manager.c#L219-L242) | 拒收写入先检查长度、可用槽及代次；普通 id 零初始化，业务结构重置；调度先选作业后解锁再执行，finish_portal 持锁区不调用无线或等待。持续失败会重试，但单次退让，不是自旋。未做并发调度穷举。 |

## P1 边界与建议

| 项 | 结论 | 依据（文件:行号） | 反例尝试与结果 |
|---|---|---|---|
| P1-A 缺应用 ID 的直接下发 | FAIL | [iot_mqtt.c:305–315](../firmware/iot_mqtt.c#L305-L315)、[iot_mqtt.c:445–464](../firmware/iot_mqtt.c#L445-L464)、[cmd_meta.c:111–118](../firmware/cmd_meta.c#L111-L118)、[app_monitor.c:284–292](../firmware/app_monitor.c#L284-L292)、[API_CONTRACT.md:64](../docs/API_CONTRACT.md#L64) | `params` 仅含 LED 动作时，桩中入队且应用 ID 为空，无法产生可关联终态；与显式非法 ID 被拒不同。契约要求服务端补齐，故不判作带合法 ID 的 P0-1 回退。建议明确无 ID 兼容范围，至少对新动作统一补 ID 或拒收。 |
| P1-B 畸形信封统计边界 | FAIL | [iot_mqtt.c:161–198](../firmware/iot_mqtt.c#L161-L198)、[iot_mqtt.c:445–462](../firmware/iot_mqtt.c#L445-L462)、[iot_mqtt.c:559–564](../firmware/iot_mqtt.c#L559-L564) | 不能承诺所有畸形包只计 dropped 或一律 400。满载扫描对 `{"id":5,` 已收 ID，仍走 400，不核验后缀；普通路径在 id 之前语法中断则无回复。拒收 ID 字面量上限 48 B，普通路径 95 B。建议区分无可恢复 ID 与仅信封无效两类统计。 |
| P1-C 停止不是取消所有后台动作 | FAIL | [provision_service.c:824–838](../firmware/provision_service.c#L824-L838)、[provision_service.c:870–887](../firmware/provision_service.c#L870-L887)、[app_main.c:59–69](../firmware/app_main.c#L59-L69)、[app_monitor.c:809–826](../firmware/app_monitor.c#L809-L826)、[sensor_drv.c:740–764](../firmware/sensor_drv.c#L740-L764) | 桩 stop 返回后模拟关闭成功，有旧配置仍会置 boot_running；主动 stop 只禁止重开 AP，未取消恢复旧 STA。清理晚于 sensor_drv_deinit 时导航恢复也可能失败。与本轮“确认关闭前不并开 STA”不冲突。建议区分进程退出与普通会话结束，明确后台任务终止契约。 |

## 独立验证

- opi 隔离目录 `~/host-scratch/fw-provision/r3/`，白名单同步 41 个文件，只有示例三元组。未运行 build.sh，SDK 仅作头文件、编译参数和工具链来源。
- ARM GNU 14.2.1：四个 `-c` 各 exit 0、警告 0，`ld -r`、`nm`、`size` exit 0。`g_reject` 448 B + `g_rej_in` 4 B + `g_rej_out` 4 B；配网对象较 R2 另增 16 B。
- 下表为本地与 opi 双端 SHA-256 一致的快照；监测和传感器源码与上轮记录相同。

| 模块 | BSS 字节 | SHA-256 |
|---|---:|---|
| [app_monitor.c:1](../firmware/app_monitor.c#L1) | 3948 | `04bfed370dedecf2e40813b599351696855ba0732bffc60255a58f21aab2bdb5` |
| [iot_mqtt.c:1](../firmware/iot_mqtt.c#L1) | 7952 | `a5f96ae8b1b97e5410e776ee6925c8cb35d115fc0a818ada25c21bb9cc2beabf` |
| [provision_service.c:1](../firmware/provision_service.c#L1) | 8128 | `18405bdda546cfc5993ce5f5eca8ee53f7d7199a1ba6230abf04d695361a0643` |
| [sensor_drv.c:1](../firmware/sensor_drv.c#L1) | 96 | `1297878e31927f8ab2119469d4ef3d06851aee4d660a44dd7e5b97951e7aea41` |

交叉编译命令（`flags` 从 R2 同路径的 C8 Ninja 提取 `-I/-D/-m*`，去掉旧示例目录和凭据定义；`OUT` 为 SDK 的 `out/nlef407/nlef407`）：

```sh
for n in iot_mqtt app_monitor provision_service sensor_drv; do
  arm-none-eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude -Ialgo $flags -imacros "$OUT/config.h" -c "$n.c" -o "$n.o"
  echo "$n rc=$?"
done
arm-none-eabi-ld -r iot_mqtt.o app_monitor.o provision_service.o sensor_drv.o -o r3.o
arm-none-eabi-size iot_mqtt.o app_monitor.o provision_service.o sensor_drv.o
arm-none-eabi-nm -g --defined-only r3.o
arm-none-eabi-nm -u r3.o
arm-none-eabi-nm -S -t d iot_mqtt.o
```

- 主机定向桩使用 `gcc -std=c99 -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I. -Iinclude -Ialgo -Istubs -x c -` 从 stdin 编译，非整组主测。首次桩缺时钟原型并误引用未抽取计数器，修正桩后验证；未改固件。
- MQTT 桩包含原实现，按行抽取监测队列、校验、执行、镜像和格式化，链接 `cmd_meta.c`；发布、锁与时钟用桩，合法动作执行入口设为不应到达。`r3_values`、`r3_san`（ASan+UBSan）、`r3_samples` 均 exit 0。5、12、回绕 12、13 帧依次得到 5/0、12/0、12/0、12/1（回复/丢弃）。`business=22 duplicate=1 envelope=12 ok`，`sample/ticket/generation ok`。
- 配网桩抽取会话截止、portal_task、finish_portal、stop，链接 `provisioning.c portal.c`，模拟 1 kHz 时钟、无线及锁；`r3_close` exit 0：`busy=320 warnings=1 stop_ms=25000 active=1 stage=7 err=6`，`close recovery old=1 empty=1 committed=1 ok`。测试调用收尾步骤，不代表真实线程时延。
- 未验证：真实 MQTT/Paho 并发、QoS0 抵达、ESP 串口日志脱敏、AP 实际关闭与 DHCP、NFC/EEPROM 与共享总线、DMA、显示和整机运行水位。

VERDICT: PASS_WITH_P1
