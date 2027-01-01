# NLEF407 代码基线与扩展点

Timeline：tree-8ce8d93ad0107eeb / fw-impl / task-18。首轮 env-map 只读回报没有创建文件；本次为独立接线笔记。以下行号以重新读取的工作树快照为准，相对 `firmware/`，不是改完之后的行号。状态为静态核对，不表示已接线、已编译或已上板。

## 固件集成精确清单

共 10 个目标文件、51 条。表中“改法”包括待接入的 API 和建议新增接口；并行音频驱动仅核对，不重复改写。控制依据 `docs/API_CONTRACT.md:58–108`；显示依据 `docs/DISPLAY_AVATAR_DESIGN.md:124–163`；NFC 依据 `docs/WIFI_PROVISION_DESIGN.md:163–175,194–199`。

| 文件 | 当前行号 | 现状 | 改法 / 调用 API | 风险或验收点 |
|---|---|---|---|---|
| `sensor_drv.c` | 11–22,29–36 | OLED/I²C 引用、就绪标志 | 引入 display.h、nfc_ndef.h，保留底层 oled.h 仅初始化；检查 APP_NFC_READ_PAGES × APP_NFC_PAGE_SIZE == NFC_USER_BYTES。 | g_nfc_ok 是探测结果；不要反过来限制探测所需的 nfc_read_user。 |
| `sensor_drv.c` | 283–302 | nfc_read_user 将 len 向上取整后向调用方写整页 | 先拒 NULL、len=0、len>64；每个寄存器 0x01..0x04 用 i2c_write_read 读到 16B 临时页，只复制 min(剩余,16)。 | 现 len=1/17/63 会写过界，>64 静默截断，极大值加法可能回绕。 |
| `sensor_drv.c` | 305–315 | nfc_write_page 拼接寄存器+16B | 检查 g_i2c、page_data、page<4；发 17B，保留 APP_NFC_WRITE_WAIT_MS=20 编程等待，传递错误。 | 四页至少约80ms；有暂存空首部则多一次页写。不要持遥测锁。 |
| `sensor_drv.c` | 317–343 | nfc_clear_user 只检查写返回 | 复用四页写后回读 helper，目标镜像 03 00 FE 后全零；64B 全比较，任何异常负返回。 | 页0成功不等于全区验清；失败不得报签收。 |
| `sensor_drv.c` | 345–359,361–381 | buffer_contains 全区子串；清失败仍返回 1 | 删除 buffer_contains；仅单条 NDEF Text：先限首字节 0x03，再 nfc_ndef_is_unlock_only(buf,64)；或先 nfc_ndef_parse 检类型再 nfc_ndef_match_unlock_token。复读去竞争，验清成功才 1，非目标 0，I/O 或验清失败负数。 | nfc_ndef.c:115–136 前者对裸 token 也会成功，后者还会裸字节子串命中，不可简单 OR。URI、外来记录不得清除。 |
| `sensor_drv.c` | 315 后、317 前 | 尚无供服务调用的整记录写接口 | 新增 int sensor_drv_nfc_write_record(const uint8_t *data, size_t len)。拒空/0/>64；复制到补零的64B镜像。写前复读，仅空白或确认自有导航可覆盖；先使长度无效，写页1..3，再提交页0，用 nfc_read_user 回读四页 memcmp，成功0。 | 目标是四页最终镜像，不是限制只能发4次写；清签收走独立已确认的清空分支。RF 变化、未知记录、写坏或验证失败均不得伪报成功。 |
| `sensor_drv.c` | 386–435,440–458 | buzzer_set 有错误码；led_warm_set 丢弃 GpioWrite 结果 | 保留 PWM1 4kHz；暖白增加可检查的 int 写接口或同步改原型；新增受门控的风扇开关写接口，只有写成功才更新输出和动画。 | PF9 高有效，PF10 归系统；PA8 MOS 未核前默认禁用，回 unsupported，不声称转速。 |
| `sensor_drv.c` | 460–468 后 | 仅 KEY0 读取 | 加 int key1_is_pressed(void)，GpioRead 失败不算按下，电平/引脚取可覆盖配置。 | PE2 不是 KEY0；硬件表索引与驱动 pin 编码不可混用。 |
| `sensor_drv.c` | 476–481,483–506 | OledInit/Clear；行补齐后 :504 OledShowString 直写 | 硬件初始化一次；oled_show_line 保留越界/NULL 返回 -1，合法行 display_set_text_line(line,text) 后返回0。删除裸文本刷屏及重复补齐。 | display_set_text_line 为 void；真正写屏只由 display_tick → display_flush_page → OledWrByte。 |
| `sensor_drv.c` | 511–553,555–572 | I2cOpen 失败直接返回；:525 NFC 探测；:544–548 PWM/LED/OLED | 记录外设就绪，避免 I²C 失败后未初始化就调屏；风扇启用时初始化/退出置关，按逆序关闭 I²C。 | NT3H 0x55 ≠ AT24C02 0x50；确认总线共享与序列化后才启用持久化。 |
| `sensor_drv.h` | 9–14,38–44 | 旧 NFC 读清/轮询与阻塞说明 | 声明 int sensor_drv_nfc_write_record(const uint8_t *data, size_t len); 约定 1..64、成功0/失败负值，注明由监测任务串行调用。 | 服务声明与驱动签名须一致；当前门户工作线程也可请求写，请桥接回监测任务或明确串行化总线。 |
| `sensor_drv.h` | 51–60 | 暖白 void、仅 KEY0、旧 OLED 文本描述 | 同步 checked LED、风扇、KEY1 声明和 KEY0 高电平注释；保留 oled_show_line(int,const char *) 兼容门面。 | 不要把驱动符号和私有静态函数混用。 |
| `app_monitor.h` | 11–14,38–53 | 线程模型；8个上报字段+本地姿态 | 补 boot_id/state_version、led_state/fan_state/manual_active、music_state/music_track_id[33]/music_volume；post 快照另带 cmd_ack_t（cmd_id[33], result, reason），映射到 cmd_id/cmd_result/cmd_reason。 | 遥测镜像与待发事件分开；无事件 cmd_id 为空，不可反复发送旧回执。 |
| `app_monitor.h` | 65–86 | 独立 setter 和 consume_report_flag | 包含 cmd_meta.h；建议新增 app_monitor_submit_cmd(const cmd_meta_t *)、按序取快照/确认已发回执接口和上报成功事件入口；保留本地 KEY0、debug、get API。 | 这些 app_monitor_* 新入口是建议名，不是现有导出；提交须深拷贝，满队列显式 busy。 |
| `app_monitor.c` | 18–36,45–51,73–102 | g_sh 两个待命令单槽、旧行缓存 | 引入 display、cmd_meta、device_ctrl、audio_service、provision_service；增加按值有界命令和回执 FIFO，监测私有 device_ctrl_t、cmd_dedup_t、租约原 ID[33]、异步音乐 ID/会话、KEY1 去抖计时。 | ack 要携带事件发生时状态快照，不能仅有 report_flag；state_version、boot_id 不属于单条命令私有状态。 |
| `app_monitor.c` | 107–119,121–130 | sh_lock/sh_unlock；报警等级 | 锁内仅交换命令/事件/快照；监测线程独占状态机，保留撞击>倾倒>温度>湿度。 | 不持锁调 I²C、GPIO、音频、显示、网络，避免回调重入。 |
| `app_monitor.c` | 135–186,293–303 | beep_start/:161、beep_tick/:185、消音 :298 忽略结果 | 保持双短鸣/测试/报警相位；首个响段 buzzer_set 成功时仅投一次 AVATAR_EV_BUZZER；消音成功不改变 ALARM。 | 报警仍允许 cmd_buzzer=0；失败不报 applied，后续响停不重复投事件。 |
| `app_monitor.c` | 191–200,275–303 | 500ms 采样点读清两槽并立即消费 | 改为 50ms 监测循环取整条 cmd_meta_t。cmd_dedup_check 首次会插入，重复回(5,0)；cmd_meta_deadline_passed 到期(3,4)，非零旧版本(2,3)。cmd_meta_validate_thresholds 一次校验候选三阈值再整体提交。 | 同一请求只查重一次；先去重再判旧版本。数值/动作/能力先预检，避免部分应用或无效续租。 |
| `app_monitor.c` | 202–233,235–244,375,383 | apply_lock_command 与 voice_play_for_alarm 直接 voice_drv_play | 保留滤波重置、静音、解锁双鸣；锁状态确认后同步 device_ctrl_apply_lock / device_ctrl_sync_defaults、display_set_lock_state。重新布防/解锁与温度、倾倒、撞击提示改 audio_service_play_prompt(对应 VOICE_ID_*)。 | 锁命令只允许0/2；湿度没有现成提示 ID。报警升级才重播，不能由 MQTT 回调发声。 |
| `app_monitor.c` | 306–340,342–351 | 传感器采集/滤波后 NFC 可覆盖当轮云锁命令 | 保持采样分频；仅非 debug 且 !provision_service_active() 才 nfc_poll_unlock。返回1才签收并请求 provision_service_nfc_restore(now_ms)，失败提示错误，不清陌生记录。 | 本地签收与云命令分开仲裁；不能把被覆盖的云命令记为成功。 |
| `app_monitor.c` | 354–386,447–470 | 判警与报警升级；每轮直接按锁状态写暖白 | 先保存 ctrl.manual_active 和 lease_cmd_id。在新报警边沿先认定抢占，device_ctrl_sync_defaults(&ctrl,g_state,alarm,默认灯,0) 会清租约；输出恢复报警优先后 bump_version，原 ID 回(4,5)。非报警先 device_ctrl_tick(&ctrl,now_ms)，到期同样原 ID 回(4,0)，再受理续租。 | device_ctrl.c:36–63,66–84 的 sync 会清，apply_manual 内部 tick 会吞到期返回；外层必须先记录，只出一种事件。报警旧租约不可复活。 |
| `app_monitor.c` | 447–470 | half_phase、PWM、PF9 默认输出 | 默认灯=ARMED灭/ALARM按250ms半相位/UNLOCKED亮。人工调用 device_ctrl_apply_led/fan，省略或0租期默认60000；共用一租约，成功后保存最后命令原 ID。按 ctrl.led_out/fan_out 写硬件，成功才触发 AVATAR_EV_LED_TOGGLE/FAN_TOGGLE。 | 报警期新人工命令回(2,5)，禁用风扇(2,1)。先预演候选 ctrl、驱动失败回退，勿因闪烁每250ms递增版本。 |
| `app_monitor.c` | 389–402,473–494 | 分段写8字段；只比对锁、报警、蜂鸣 | 将输出、音乐、租约与版本一起锁内镜像；cmd_ack_set 构造回执，排队时才 accepted(0)，每次接收一次终态 1/2/3/5。每次 applied 引起的状态变化仅 device_ctrl_bump_version 一次；租约事件另加一次。 | 同轮到期+续租须保留两个版本的快照；duplicate 不覆盖首个终态；timeout(4)不是第二个命令终态。 |
| `app_monitor.c` | 404–442,100–102,557 | 组4行、补齐缓存、:436 oled_show_line | 去掉 g_oled_cache/g_oled_valid 和二次补空，改 display_set_text_line 或 oled_show_line 兼容转发。SPLIT 每行仅10字符，主动编排状态、温湿度与告警；配网提示服从报警。 | 旧 STATE:UNLOCK 长12会截断；原循环读到 NUL 后还继续读未初始化尾部。 |
| `app_monitor.c` | 499–516,633–638 | KEY0 2s 重布防，无 KEY1 | 保留 KEY0；另读 KEY1，去抖连续≥3000ms 调 provision_service_start(now_ms)，松手复位；每轮 provision_service_tick(now_ms)，读 provision_service_get_status 供显示。 | 不在按键分支发起阻塞连接；未核按键极性时不可因上电电平自动重配。 |
| `app_monitor.c` | 521–565,566–579 | osMutexNew 与状态清零，:572–575 四行开机文本 | cmd_dedup_init、device_ctrl_init(&ctrl,boot_id,now_ms)；boot_id 重启须变化，版本从0开始。硬件就绪后 display_init(now_ms) → display_set_mode(DISPLAY_MODE_TEXT,now_ms) → 写四行 → display_tick(now_ms) 完成首帧，下一轮再切 DISPLAY_MODE_SPLIT。 | display.c:20 默认 SPLIT，不主动切 TEXT 会截首屏；首次采样不可先覆盖，报警优先。仅用复位后固定 tick 不能保证 boot_id 变化。 |
| `app_monitor.c` | 581–586,598–622 | 关蜂鸣/暖白；离线 JSON 320B | 退出撤销手动输出和事件，先停外部投递再释放资源。离线打印复用遥测格式化器并验证长度，不消费待发回执。 | 不伪造断网执行或重放；现320B不足扩展报文。 |
| `app_monitor.c` | 624–645 | tick=0 即采样；osDelay(APP_TICK_MS) 相对延时 | 每轮用单调毫秒值驱动按键/配网、分频采样与判警、到期或抢占、命令执行、音频结果、输出快照；再 display_set_lock_state、处理确认事件、display_tick。节拍目标50ms。 | osKernelGetTickCount 配 osKernelGetTickFreq；按差值换算并处理32位回绕。I²C、写页、整屏代价不可忽略。 |
| `app_monitor.c` | 647–687,689–730,732–746 | getters、单字段 setter、读清 report_flag | 保留 getter；setter 兼容门面统一入队，原子提交关联阈值。普通上报标记与命令回执分离；独立待播 ID 匹配音乐结果，避免其它命令覆盖。 | 只在执行成功后回执/动画；请求接收、MQTT set_reply 和开始预缓冲都不算已播放。 |
| `app_monitor.c` | 191–200,624–645 | 尚无音乐动作和异步确认 | audio_service_tick(now_ms) 每轮一次。POST 动作落到 audio_service_music_cmd(cmd,track_id,volume,now_ms)，纯音量 audio_service_set_volume(volume)。以 audio_service_music_state/track_id/volume 同步 device_ctrl_set_music，立即复制借用的 track_id。 | audio_service.h:11–35，命令0/1/2/3=停/播/暂停/下一首；状态0/1/2/3=停/播/暂停/预缓冲，不直接上报 as_state_t。未带音量传 -1。 |
| `app_monitor.c` | 389–402,624–645 | 尚无音乐/网络/人工短事件 | 保留异步命令原 ID、接收时刻、预期曲目和会话；预取先 accepted+LOADING，匹配 PLAYING 才 applied+AVATAR_EV_MUSIC，超时取消旧意图，失败回 no_track 或 stream_unavailable。发布成功由 MQTT 通知监测任务，再 display_post_event(ev,now_ms,600)。 | 请求 200、重复、过期不播成功事件；AVATAR_EV_NET_REPORT 只代表本地发布。display.c:63–73 单事件槽，不同装饰可能替换，建议业务层舍弃过时事件并优先人工动作。 |
| `iot_mqtt.c` | 22–50,53–76 | 包含编译期配置；extern WifiStaConnect；本地 payload 512B | 保留云鉴权来源和三个主题；加入 cmd_meta.h、provision_service.h，移除直接连 WiFi 的 extern。区分有界 RX/TX、信封回复和执行回执。 | MQTT_CLI_SEND/RECV_BUF_SIZE 各1024；主题含 NUL 共64。考虑 MQTT 帧头和 topic，不把上限等同 JSON 容量。 |
| `iot_mqtt.c` | 109–133,301–364 | build_topics、一次建链，:352–354 QOS0 订阅 | 保留 post/set/set_reply 路径、订阅和断线回调；连前及成功后均复核 provision_service_active/connected 与会话有效性。 | reply 超长目前直接禁用；上线前验证实际长度，超长需显式处理，不能声称已发送。 |
| `iot_mqtt.c` | 137–184 | json_get_token 在全文 strstr，空/错/缺键不分 | 保留小型 token 接口风格，但限定顶层 id 和 params 对象边界，区分缺省/错误，严格类型、整串数值和长度校验，拒重复键、超长、NUL、溢出和坏 JSON。 | atoi 非法可变0；strtod(NULL endptr) 接受尾垃圾。忽略未知键仍须 cmd_meta_has_action。 |
| `iot_mqtt.c` | 187–239 | handle_property_set 边解析边调用旧五个 setter | cmd_meta_reset 后将 cmd_lock_state、cmd_buzzer、temp_min、temp_max、tilt_max 填值+has 位，另解析 cmd_id、cmd_ttl_ms、state_version、cmd_led、cmd_fan、manual_timeout_ms、cmd_music、cmd_track_id、cmd_volume。用 cmd_meta_valid_*，整条复制进监测队列。 | cmd_meta.h:67–87 没有 has_ttl；省略 TTL 默认10000，显式0非法。锁仅0/2，三开关仅0/1，play=1必带曲目。原五项兼容；显式非法 ID 不得降级为无 ID。 |
| `iot_mqtt.c` | 242–269 | property_set_callback 截断后打印整包并执行 | 回调只做非阻塞接收投递：先查 payloadlen、retained，复制有效字节、接收时刻和会话到有界槽；MQTT 任务解析并投递 cmd_meta_t，recv_ms 不得改为出队时刻。 | 不得保留厂商 message 指针；超长拒绝而非执行前缀，拒 retained 重放，脱敏日志。队列满必须显式拒绝。 |
| `iot_mqtt.c` | 271–289,291–296 | 回调内 MqttApiPublish 发送 set_reply；断线只改位 | 把 reply 移至 MQTT 任务，原样回显平台信封 id，200仅已接收、400拒收；与应用 cmd_id 和 post 的自增 id 分离。 | 避免 Paho 回调内重入 publish；过期连接回调不能破坏新会话。 |
| `iot_mqtt.c` | 383–432 | publish_property_post 只发8项，:426 实际发布 | 取事件一致快照，params 增 boot_id/state_version、led_state/fan_state/manual_active、music_state/music_track_id/music_volume、cmd_id/cmd_result/cmd_reason。检查 snprintf 边界；成功才确认出队并通知监测网络事件。 | 无回执 cmd_id 为空；不得用一份最新镜像覆盖多个结果，QoS0 不是云确认。失败不当成功，重连不伪造旧回执。 |
| `iot_mqtt.c` | 437–450,467–470 | wifi_connect_forever 打印 SSID、直连、失败等2s；仅启动时调用 | 改为可停止的 WiFi 就绪门：有配置且非配网时 provision_service_boot_connect(now_ms) 异步发起，provision_service_wait_connected(短超时)==0 才进入 MQTT；无配置留给监测/启动路径自动开启。 | boot_connect 返回0仅代表工作线程创建/已在运行或已连接；wait 无配置立即 -1，需退避，不能忙轮询或永久退出。 |
| `iot_mqtt.c` | 452–466,471–511 | 连接、5s退避、周期/变化上报 | 在每轮、重连/分片退避、发送前检查 active 或 !connected；暂停时 mqtt_cleanup，确认停止并等待，恢复后重订阅、先发当前状态快照。每轮限量处理 RX、reply、终态队列。 | 启动 build_topics 失败也不能阻断离线配网。不要在配网中重复 start；旧命令不离线重放。 |
| `iot_mqtt.c` | 366–380,513–545 | cleanup 仅在 g_connected 时 Disconnect；stop 同时清两个标志 | 增加暂停/停止确认与会话代次，由原任务断开再置离线，待旧任务退出才释放依赖；继续保留 publish_now 调试入口。 | 若先将 connected 清零则 cleanup 跳过断开；4096 栈上已有大结构，新增队列需静态有界且复核栈水位。 |
| `include/app_config.h` | 19–25,31–37 | 平台参数、编译期 WiFi 占位、连接超时 | 保留 MQTT 参数；增加下表控制台及配网宏，统一 #ifndef 覆盖。持久化配置和门户替代 MQTT 直读 APP_WIFI_*。 | 配置错误与无配置区分；不要在头文件、日志、NFC 放真实凭据。 |
| `include/app_config.h` | 42–51,93–98,107–119 | 既有节拍/音量、NFC 4×16、PF9/KEY0、OLED4×16 | 在音量后加音频宏，按键附近加 KEY1、风扇使能/有效电平；保留现有 NFC、显示尺寸。 | 不要把4×10 SPLIT 宽度改成全局 APP_OLED_COLS；勿重复定义模块私有常量。 |
| `BUILD.gn` | 8–16 | 7 个源文件，:13 voice_drv.c，:14 起算法 | 在 :13 后 :14 前依次登记 oled_fb.c、avatar.c、display.c；ima_adpcm.c、audio_stream.c、audio_arbiter.c、stream_client.c、audio_service.c；nfc_ndef.c、config_store.c、portal.c、provisioning.c、wifi_manager.c、provision_service.c；cmd_meta.c、device_ctrl.c。 | 共新增16、目标23个 .c；服务实现实际落盘后才启用；font5x7.h 不登记，host_test/stubs 不进板端。 |
| `BUILD.gn` | 18–22,26–32 | 私有和 public 均为 .、include、algo | 新模块同目录不需新路径；真实构建验证 oled.h、esp_device.h、lwip/inet.h、lwip/sockets.h、CMSIS、audio.h 的 SDK 导出。 | 不要把 host stubs 加到板端来掩盖缺头或 ABI 错误。 |
| `app_main.c` | 13–17,22–42 | monitor → voice_drv_init/BOOT → iot_mqtt_start → app_monitor_task | 引入两服务头；app_monitor_init 成功后取 now_ms，audio_service_init(now_ms) 成功再 audio_service_play_prompt(VOICE_ID_BOOT)；provision_service_init(now_ms) 成功且 !provision_service_has_config() 则 provision_service_start(now_ms)，有配置则 provision_service_boot_connect(now_ms)；再 iot_mqtt_start、app_monitor_task(NULL)。 | audio_service_init 已调用 voice_drv_init，不保留原独立初始化。I/O 初始化失败不同于无配置；网络/音频失败不阻塞监测。 |
| `app_main.c` | 44–50 | 依次停 MQTT、voice、监测 | 先停止并确认 MQTT 不再访问共享状态；audio_service_deinit() 内部会调用 voice_drv_deinit()；provision_service_stop() 后确认 worker 退出，再 app_monitor_deinit()。 | provision_service_stop 不一定是全服务销毁；不得在任务仍持有 I²C/DMA 时释放。 |
| `app_main.c` | 55–83,88–138 | debug/net/voice 三命令及 ColdChainReg | 保持命令、注册顺序、栈参数、APP_FEATURE_INIT 不动；确认 voice_drv_play 兼容入口仍走唯一所有者。 | 主命令仍最后注册并自启，不另建监测线程。 |
| `voice_drv.h` | 20–26,29–41,43–57 | 已新增 voice_music_ops_t 和锁、音乐绑定 API | 集成方只消费 VOICE_ID_*、兼容 shell 和 audio_service.h；绑定回调交给音频服务。 | bridge 调用时已持音频锁，回调不得二次取锁或与 g_sh 嵌套。 |
| `voice_drv.c` | 61–95,176–230,238–299 | 已拆 g_alarm/g_prompt、clip_active、music_step 和双缓冲 | 保留提示解码与音乐共用 DMA 的现有实现，报警只投递到现有所有者，不从监测线程另开播放器。 | 低优先级提示不能压制报警；曲目 epoch 变化须丢旧缓冲。 |
| `voice_drv.c` | 301–356,358–407,409–461 | voice_task 内 AudioInit/Open/调音/Close；外层是启动、排队、音量控制 | 集成核对只创建一个 voice_task，复用音频服务生命周期；高层不调用 AudioPlayer*，不重复包含生成素材。 | 音量请求值未必等于物理音量，未就绪/失败不得宣称播放成功。 |

## 旧行号复核

- app_monitor.c、sensor_drv.c、iot_mqtt.c、app_main.c：按函数定义和闭括号重算 77 个函数区间，仍与首轮一致。app_monitor.h、sensor_drv.h、include/app_config.h、BUILD.gn 的目标段未漂移。首轮中 :342/:404 是注释；实际 NFC 调用 :343、文字刷新 :436，启动直写 :572–575。
- voice_drv.c：ima_decode_nibble 64–101→97–134；ima_init_ctx 103–111→136–144；fill_dma_buffer 114–141→147–174；play_clip_blocking 143–197→176–230；voice_task 199–212→301–356；voice_drv_init 214–256→358–391；voice_drv_deinit 258–267→393–407；voice_drv_is_ready 269–272→409–417；voice_drv_play 274–281→419–438；voice_drv_set_vol 283–294→440–451。
- voice_drv.h：ID 宏 17–23→20–26；init/deinit/is_ready/play/set_vol 原 26/29/32/35/38→29/32/35/38/41；43–57 新增音乐桥。stubs/oled.h:20–26 旧接口仍在，但已增加 :27–29 OledWrByte、OledDrawVerticalByte、OledDrawBmp，旧“无页写字节接口”结论失效。
- 本次复核仅限设备端清单及依赖，不沿用旧版文档编号、服务端或网页接口结论。当前契约元数据 :58–74、回执 :76–108、配网/NFC :282–295。

## 服务接线与并发复核

- `audio_service.h:23–35` 对应 `audio_service.c` 的 audio_service_ 前缀：init 377–412；deinit 414–433；tick 435–449；play_prompt 451–454；on_prompt_done 456–459；music_cmd 461–502；set_volume 504–507；music_state 509–517；track_id 519–527；volume 529–532。
- `provision_service.h:20–31` 对应 `provision_service.c` 的 provision_service_ 前缀：nfc_restore 132–137；init 157–175；get_status 177–187；active 189–194；connected 196–201；config 203–210；has_config 212–215；wait_connected 217–227；tick 229–246；boot_connect 272–291；start 649–674；stop 676–690。
- 音频：音频服务负责绑定 voice_music_ops_t，并单独创建 music_net；语音所有者才调用 AudioPlayer*。`audio_service.c` 的 parse_endpoint 仅接收 HTTP IPv4 字面地址，导航 build_console 却强制 HTTPS 且不携带原前缀。单一 CONSOLE_BASE_URL 不保证两个地址都可访问；部署前核对 HTTPS 入口与音频入口，明文网络不传长期凭据。
- 音乐 NEXT 未提供 track_id 时复用当前曲目，并不自动搜索下一首；请由选曲端明确指定目标。服务只暴露整体状态，没有携带 cmd_id 的完成通知。监测侧须限制同一时刻待确认点播数，避免旧命令误认新曲开始。
- 配网：provision_service_tick 是状态维护，服务内部 run_portal 才调用 prov_tick；禁止在监测任务再推进同一 prov_ctx_t。wait_connected 使用相对超时，必须核对 CMSIS tick 频率。wifi_mgr_internet_check 目前返回 -1，不能由有 IP 推定互联网可达。
- 服务与驱动之间确认锁序及退出语义。写导航使用空白/自有记录复核，签收消费后恢复；门户可能从工作线程调用写接口，不能只用 active 标志代替对已开始 I²C 事务的同步。切网前 MQTT 必须确认已暂停；stop 不能仅视为全局线程销毁。
- 长度检查：按原8项加11项扩展、32字节命令/曲目 ID、10位报文/启动/版本号、5个两位小数构造无空格 ASCII property post，样例 477 B（未含 NUL），并非通用上限。离线320B不够，在线512B余量有限；优先复用单一有界序列化器并测试极值。

## 配置宏与已有常量

下表区分新模块实际引用与设计建议。宏在 `include/app_config.h` 以 `#ifndef` 提供可覆盖的安全默认值；值与设计基线分别看 `docs/AUDIO_STREAM_DESIGN.md:112–141`、`docs/WIFI_PROVISION_DESIGN.md:98–119,141–175` 和 `docs/CONSOLE_DESIGN.md:33–49`。

| 宏 / 建议名 | 默认 / 约束 | 实际 grep 命中（含回退定义） | 接线说明 |
|---|---|---|---|
| `CONSOLE_BASE_URL` | 两处本地回退均 http://192.168.1.100:8000；集中配置请覆盖为授权的可信源 | provision_service.c:16,17,86；audio_service.c:29,30,390 | 两服务共用，NFC 输出 HTTPS /console?d=…，完整 ASCII ≤48B，不能附 token 或用户信息。 |
| `CONSOLE_TOKEN` | 默认空，生产由构建私有配置注入 | audio_service.c:32,33,300 | 仅 X-Console-Token；stream_client.h:26 的 token[40] 限最多39B，禁路径和日志泄露。 |
| `AUDIO_STREAM_RING_BYTES` | 16384u | audio_service.c:17,18,36,53 | 要求2的幂且≥528B，另算 DMA 2×8192B、解码 stage 与任务栈，不预设外扩 SRAM。 |
| `AUDIO_STREAM_PREFILL_MS` | 2000u | audio_service.c:20,21,47 | 8000Hz/256 默认整块向上取63块×144B=9072B；as_init 参数是字节而非毫秒。变长块不能只按网络字节推算时长。 |
| `AUDIO_STREAM_SAMPLE_RATE` | 8000u | 计划新增，扫描时未引用 | 集成建议名，若新增应在使用处断言与 IMA_SAMPLE_RATE 一致；服务现直接用 ima_adpcm.h:9 的常量，不改16kHz提示音/I²S。 |
| `AUDIO_STREAM_BLOCK_SAMPLES` | 256u | audio_service.c:23,24,39,46,48 | 建议块长；接收以块头为准，支持 1..1024。 |
| `AUDIO_DEFAULT_VOLUME` | 60 | audio_service.c:26,27,411 | 新增服务实用宏；提示音 APP_VOICE_SPK_VOL=80 不同。初始化快照用 audio_service_volume()，避免 device_ctrl_init 默认80与实际音乐音量不同。 |
| `MUSIC_STREAM_PORT` | 不必新增独立端口宏 | 计划新增，扫描时未引用 | 当前取 CONSOLE_BASE_URL 内显式端口，否则80；不要新增无效配置开关。 |
| `PROV_AP_SSID` | NLEF407-Setup（演示回退） | provision_service.c:19,20,620,655,671 | 非空，≤32B；生产宜区分设备。 |
| `PROV_AP_PASSWORD` | 当前演示可空，生产须受控配置 | provision_service.c:22,23,620,655,656 | prov_enter 额外限制≤16B；不得把静态口令写入可提交文件。 |
| `PROV_PORTAL_IDLE_MS` | 600000u | provision_service.c:25,26,168,619 | 门户会话空闲超时；provisioning.c:33 默认同值。 |
| `PROV_TRIAL_TIMEOUT_MS` | 15000u | provision_service.c:28,29,169 | 与 APP_WIFI_CONNECT_TIMEOUT_MS=15000 对齐，后者仍供 wifi_manager.c:205 worker 使用。 |
| `APP_GPIO_KEY1、APP_KEY1_PRESSED_LEVEL、APP_KEY1_LONG_PRESS_MS` | PE2 待核，3000u | 计划新增，扫描时未引用 | 建议新增。硬件表行号2不是已证实的驱动 pin；按 16×group+pin 推算66，极性需核实，不能照抄 KEY0。 |
| `APP_FAN_ENABLE、APP_GPIO_FAN、APP_GPIO_FAN_ACTIVE_LEVEL` | 默认0禁用、PA8 待核、高有效 | 计划新增，扫描时未引用 | 建议新增。编码推算8，不直接使用硬件表逻辑序号5。未核负载、MOS、感性保护前不得开启。 |
| `APP_CMD_QUEUE_DEPTH、APP_ACK_QUEUE_DEPTH` | 按并发和静态 RAM 预算确定 | 计划新增，扫描时未引用 | 建议新增。回执需容纳同轮多个终态及到期事件，满时先背压，禁止覆盖。 |

- 非头保护的 `#ifndef`：NFC_UNLOCK_TOKEN@nfc_ndef.h:9；CONSOLE_BASE_URL@provision_service.c:16；PROV_AP_SSID@provision_service.c:19；PROV_AP_PASSWORD@provision_service.c:22；PROV_PORTAL_IDLE_MS@provision_service.c:25；PROV_TRIAL_TIMEOUT_MS@provision_service.c:28；AUDIO_STREAM_RING_BYTES@audio_service.c:17；AUDIO_STREAM_PREFILL_MS@audio_service.c:20；AUDIO_STREAM_BLOCK_SAMPLES@audio_service.c:23；AUDIO_DEFAULT_VOLUME@audio_service.c:26；CONSOLE_BASE_URL@audio_service.c:29；CONSOLE_TOKEN@audio_service.c:32。
- 现成 APP_* 引用：nfc_ndef.h:9–10 使用 APP_NFC_UNLOCK_PASSWORD；wifi_manager.c:82,205 使用 APP_I2C_BUS_NUM、APP_WIFI_CONNECT_TIMEOUT_MS；voice_drv.c:24–25 回退 APP_VOICE_SPK_VOL。模块名称与设置分开，不把纯模块内的常量误记成待定义宏。
- 不要重复定义：oled_fb.h:7–9 的 FB_WIDTH/HEIGHT/PAGES=128/64/8；ima_adpcm.h:8–12 的头16、采样8000、最大块1024及 flags；nfc_ndef.h:8 的 NFC_USER_BYTES=64；config_store.h:7–8 的 CFG_SSID_MAX/PWD_MAX=32/64；portal.h:6–8 的 PORTAL_SCAN_INTERVAL_MS/BODY_MAX/AP_MAX=5000/2048/16。
- cmd_meta.h:13–16 的 CMD_ID_MAX_LEN/DEFAULT_TTL_MS/DEDUP_SLOTS/DEDUP_WINDOW_MS=32/10000/8/30000；device_ctrl.h:11–12 的 DEVICE_CTRL_PREEMPTED=-2、DEVICE_CTRL_DEFAULT_TIMEOUT_MS=60000。硬编码枚举 EEPROM_ADDR/SIZE/PAGE 在 wifi_manager.c:12 为 0x50/256/8；未核硬件前不得真实写。

## 符号与依赖核验

- 方法：对清单中的 .c/.h 逐文件 grep 文件作用域函数声明/定义，排除 static、extern 引用和原型后计定义；另查非 static 全局数据。以完整标识符边界反查原固件、algo、10 个 stubs 和两个既有 SDK 链接 map。不对凭据文件执行搜索。
- 已落盘 16 个新 .c，非 static 函数定义 148 个，声明及实现去重后共 148 个名称；新增模块间同名定义 0，旧固件/桩完整名称命中 0，两份 map 命中 0，额外非 static 全局数据候选 0。重名清单：无（仅上述范围）。
- 按 .c 定义数：oled_fb.c 16；avatar.c 5；display.c 9；ima_adpcm.c 4；audio_stream.c 12；audio_arbiter.c 7；stream_client.c 6；nfc_ndef.c 7；config_store.c 3；portal.c 7；provisioning.c 7；wifi_manager.c 16；cmd_meta.c 17；device_ctrl.c 10；provision_service.c 12；audio_service.c 10。
- 列出的模块公开函数声明均有匹配定义。 `sensor_drv_nfc_write_record` 是待新增的驱动依赖，服务侧声明不是重复定义。
- SDK 证据：`tools/toolchain/build_output/nlef407_baseline/OHOS_Image.map` :9900/9903/12516/12551 与 `tools/toolchain/out/OHOS_Image.map` :9459/9462/12167/12287 依次有 osKernelGetTickCount、osKernelGetTickFreq、EspWifiApOpen、OledWrByte。SDK 源码只有压缩包，未展开、未遍历未链接对象或所有 SDK 头宏，不能由 map 无命中推出完整 SDK 一定无冲突。
- 本地主机桩 cmsis_os2.h:66–71 没有 tick 计数/频率和队列操作，且无 esp_device.h、lwIP 桩；需用真实 SDK 编译或另做按需 mock，不在 GN 中引入桩。

## 合流前最小回归清单

1. NFC：0/1/15/16/17/63/64/65B 守卫区；单条签收、裸字节、URI、畸形、混合、RF 竞争、四页分别失败与最后回读不符。
2. 显示：首帧 TEXT → SPLIT，短文本替长、错误与报警压制装饰、签收后恢复、静止未变化页不刷；实测整帧耗时与采样抖动。
3. 控制：旧五项、多阈值跨旧区间、重复/过期/旧版本/retained/超长、队列满、同轮到期再续、报警抢占后解警不复活、计数回绕。
4. 音频：无端点时仍可本地提示；PLAY/PAUSE/NEXT/STOP、预取失败、超时取消、报警中断与恢复、晚到旧会话数据。
5. 配网：空配置、读故障、旧网不可达、KEY1 长按一次、试连及退出时暂停重连、恢复后仅上报真实状态。最终以板端 GN 链接、栈水位和现场验收为准。

