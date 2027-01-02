# 固件集成返工复审：设备回执、传感器与配网

`tree-8ce8d93ad0107eeb / fw-impl / task-30`。只读工作树；未改固件，未跑整机脚本，未接真实设备或服务。

**不放行：P0 通过 8/11，P1 通过 3/3，公开符号缺定义已修。** 编译成功不能消除 P0-1、P0-4、P0-10。结论按下方 SHA-256 快照；未将其他代理的测试算入独立结果。

## 对抗式检查

| 项 | 结论 | 依据（文件:行号） | 反例尝试及结果 |
|---|---|---|---|
| P0-1 非法值终态 | FAIL | [iot_mqtt.c:223–289](../firmware/iot_mqtt.c#L223-L289)、[iot_mqtt.c:332](../firmware/iot_mqtt.c#L332)、[iot_mqtt.c:369–392](../firmware/iot_mqtt.c#L369-L392)、[iot_mqtt.c:457–476](../firmware/iot_mqtt.c#L457-L476)、[cmd_meta.h:67–87](../firmware/cmd_meta.h#L67-L87)、[app_monitor.c:497–515](../firmware/app_monitor.c#L497-L515)、[app_monitor.c:644–659](../firmware/app_monitor.c#L644-L659) | 合法信封及 cmd_id，分别送锁值 1、PLAY 缺曲目/非法 ID、温限 130、音量 101、音乐枚举 7、TTL=0，7/7 在 decode 即返回 -1；合法 LED 对照为 0。dispatch 短路不入队，只回平台 400，设备无 (2,2)/(2,7)。整数/浮点槽可容纳这些数值；超长 ID 或类型错误需保留错误标记而非截断。 |
| P0-2 幂等版本 | PASS | [app_monitor.c:571–613](../firmware/app_monitor.c#L571-L613)、[app_monitor.c:635–640](../firmware/app_monitor.c#L635-L640)、[device_ctrl.c:66–92](../firmware/device_ctrl.c#L66-L92) | 桩中已静音再静音版本仍 0；首次点亮 LED 变 1、同值续租仍 1。比较输出、手动态、静音/鸣叫状态、阈值和音量，不以收到动作或续租时间作为变更。 |
| P0-3 测量污染 | PASS | [app_monitor.c:189–217](../firmware/app_monitor.c#L189-L217)、[app_monitor.c:269–293](../firmware/app_monitor.c#L269-L293)、[app_monitor.c:451–452](../firmware/app_monitor.c#L451-L452)、[app_monitor.c:829–856](../firmware/app_monitor.c#L829-L856)、[iot_mqtt.c:597–610](../firmware/iot_mqtt.c#L597-L610)、[pipeline.py:240–254](../server/pipeline.py#L240-L254) | 同 tick 新样本+回执：桩中回执没有温湿度、倾角、合加速度，下一状态帧才有样本；重连 peek_state(...,1) 主动丢弃离线旧样本。纯事件不推进后端样本时间。 |
| P0-4 RX 满 | FAIL | [iot_mqtt.c:55–64](../firmware/iot_mqtt.c#L55-L64)、[iot_mqtt.c:123–140](../firmware/iot_mqtt.c#L123-L140)、[iot_mqtt.c:457–476](../firmware/iot_mqtt.c#L457-L476) | 暂停消费连续送五个不同信封 ID。前三帧普通，第 4 帧仅可拒收，第 5 帧只加 dropped，已失 ID，绝无逐帧 400。ARM nm：g_rx=4144 B，4×1036 B；拒收深度 1，借用现有第 4 槽（专用新增 0 B，等价占用 1036 B）；g_dropped=4 B。 |
| P0-5 代次原子性 | PASS | [app_monitor.c:189–233](../firmware/app_monitor.c#L189-L233)、[app_monitor.c:269–293](../firmware/app_monitor.c#L269-L293)、[iot_mqtt.c:448–454](../firmware/iot_mqtt.c#L448-L454)、[iot_mqtt.c:597–610](../firmware/iot_mqtt.c#L597-L610) | 桩先取旧状态，再置报警并产生新样本，再确认旧帧，报告位和新样本均保留。同锁快照；事件按队头 ticket，状态按 generation，样本按 sample_id 分开确认。只在发布成功后传完整快照，不再预清报告位。 |
| P0-6 点播失败、TTL | PASS | [app_monitor.c:530–569](../firmware/app_monitor.c#L530-L569)、[app_monitor.c:588–592](../firmware/app_monitor.c#L588-L592)、[app_monitor.c:625–640](../firmware/app_monitor.c#L625-L640)、[audio_service.c:493–518](../firmware/audio_service.c#L493-L518) | 起始音量 60、目标 27。桩模拟预缓冲失败、到期仍未播，均保持音量及版本；截止时已 PLAYING 且 ID 相同先 applied，音量转 27、版本仅 +1。后到单独音量命令取消待播音量。以监测观察到的状态为准，无 DMA 精确起播时间戳。 |
| P0-7 F05 | PASS | [provision_service.h:8–19](../firmware/provision_service.h#L8-L19)、[provision_service.c:354–364](../firmware/provision_service.c#L354-L364)、[provision_service.c:440–455](../firmware/provision_service.c#L440-L455)、[provision_service.c:712–731](../firmware/provision_service.c#L712-L731)、[app_monitor.c:710–740](../firmware/app_monitor.c#L710-L740) | 令 AP/STA 地址不同，AP 态读已监听的 ap_ip，未就绪显示等待；IP 查询失败虽回退默认值，但绑定失败不发布。成功后若报警持续超过 5 s，show_ip 回待显示，解除再计 5 s；断网/重新配网取消。 |
| P0-8 NFC 所有权 | PASS | [sensor_drv.c:384–407](../firmware/sensor_drv.c#L384-L407)、[sensor_drv.c:410–503](../firmware/sensor_drv.c#L410-L503)、[sensor_drv.c:526–541](../firmware/sensor_drv.c#L526-L541)、[nfc_ndef.c:71–112](../firmware/nfc_ndef.c#L71-L112)、[provision_service.c:118–165](../firmware/provision_service.c#L118-L165) | 针对标签上已有内容：同主机异 ID、异主机、无自有证据但复读一致、已有控制台时换 setup、尾部混写、畸形长度均拒绝；空白/无自有镜像时单 setup 允许。清空重读确认后写四页，全区比对。限制：新候选仅验主机及格式，桩确认同主机异 ID 也可通过候选检查；设备 ID 由唯一生产调用方生成，非驱动独立鉴别。 |
| P0-9 异步签收 | PASS | [app_monitor.c:415–422](../firmware/app_monitor.c#L415-L422)、[app_monitor.c:443–448](../firmware/app_monitor.c#L443-L448)、[provision_service.c:186–219](../firmware/provision_service.c#L186-L219)、[provision_service.c:311–321](../firmware/provision_service.c#L311-L321)、[provision_service.c:809–825](../firmware/provision_service.c#L809-L825)、[sensor_drv.c:185–233](../firmware/sensor_drv.c#L185-L233)、[sensor_drv.c:321–328](../firmware/sensor_drv.c#L321-L328)、[sensor_drv.c:526–541](../firmware/sensor_drv.c#L526-L541) | 换卡或验清失败：worker 返回 -1，不解锁。重复请求合并，结果读取消费一次，再读 0；只有 1 解锁。监测仍做只读轮询，清空/恢复在独立线程。整笔 SHT 命令、等待及读取与 LIS、NFC 共锁保护，忙时采样跳过；不保证 EEPROM 等其他模块共锁。清空成功后恢复导航失败按接口约定不撤销签收。 |
| P0-10 AP 会话 | FAIL | [provision_service.c:74–103](../firmware/provision_service.c#L74-L103)、[provision_service.c:324–375](../firmware/provision_service.c#L324-L375)、[provision_service.c:754–807](../firmware/provision_service.c#L754-L807)、[provisioning.c:87–104](../firmware/provisioning.c#L87-L104)、[wifi_manager.c:219–242](../firmware/wifi_manager.c#L219-L242)、[wifi_manager.c:267–271](../firmware/wifi_manager.c#L267-L271)、[WIFI_PROVISION_DESIGN.md:213–217](../docs/WIFI_PROVISION_DESIGN.md#L213-L217) | 会话生成 8 位非空值，时钟、设备 ID 与滚动状态参与，配置非空则覆盖；两次模拟会话不同，跨回绕到期即撤销 running。未见经日志、HTTP、MQTT 或 NFC 发布。反例：关 AP 回调持续忙，100 次 prov_exit 均失败且 ap_active=1。外层无界重试，清 active、安排旧 STA 恢复都在其后，硬时限只保证发起停机，不保证完成。 |
| P0-11 EEPROM | PASS | [config_store.c:35–44](../firmware/config_store.c#L35-L44)、[config_store.c:59–78](../firmware/config_store.c#L59-L78)、[provisioning.c:136–150](../firmware/provisioning.c#L136-L150)、[wifi_manager.c:67–75](../firmware/wifi_manager.c#L67-L75)、[config_store.h:27–30](../firmware/config_store.h#L27-L30) | 相同 SSID、口令、flags，故意变更输入 seq，实测 0 次写、持久 seq 仍 1；只变 flags 后 seq=2。缓存仍按预期 +1，会与介质不同；实际选槽、下次序号均从有效槽重算，不依赖缓存，不能把 RAM seq 用作持久化证明。 |
| P1-1 有界退出 | PASS | [iot_mqtt.c:40–48](../firmware/iot_mqtt.c#L40-L48)、[iot_mqtt.c:549–580](../firmware/iot_mqtt.c#L549-L580)、[iot_mqtt.c:616–665](../firmware/iot_mqtt.c#L616-L665)、[app_monitor.c:134–139](../firmware/app_monitor.c#L134-L139)、[app_main.c:59–68](../firmware/app_main.c#L59-L68) | 断开/反初始化持续失败：单次清理等待 1 s，调用方等待 worker 最多 2 s；未空闲则保留依赖。并非强杀任务，底层阻塞或永久失败时仍可能无法重新启动。 |
| P1-2 倾角注入 | PASS | [app_monitor.c:387–411](../firmware/app_monitor.c#L387-L411)、[app_monitor.c:469–487](../firmware/app_monitor.c#L469-L487)、[algo_core.c:69–82](../firmware/algo/algo_core.c#L69-L82)、[app_config.h:102–103](../firmware/include/app_config.h#L102-L103) | 桩在 phase 5 得 roll=60.000°，超过默认 35° 且持续 20 样本，大于确认 3 样本。若改阈值 ≥60° 或已有高优先级锁存报警，不保证另报倾倒。 |
| P1-3 无配置退出 | PASS | [provision_service.c:367–375](../firmware/provision_service.c#L367-L375)、[provision_service.c:694–705](../firmware/provision_service.c#L694-L705)、[provision_service.c:795–806](../firmware/provision_service.c#L795-L806)、[provision_service.c:837–854](../firmware/provision_service.c#L837-L854) | 无旧配置空闲超时，退出后记错误并在 5 s 后自动再入一次；第二次不无限重开。主动 stop 清重试。前提是关 AP 成功，否则同 P0-10。 |
| 链接阻塞 | PASS | [app_monitor.h:104](../firmware/app_monitor.h#L104)、[app_monitor.c:130–139](../firmware/app_monitor.c#L130-L139)、[app_monitor.c:771–777](../firmware/app_monitor.c#L771-L777)、[app_monitor.c:809–814](../firmware/app_monitor.c#L809-L814)、[app_main.c:62](../firmware/app_main.c#L62)、[iot_mqtt.c:408–411](../firmware/iot_mqtt.c#L408-L411) | 初始快照 nm 确为 U；补丁后监测对象已定义 app_monitor_mqtt_idle，依赖的 iot_mqtt_worker_alive 由 MQTT 对象提供。三个头共 56/56 在对应实现与合并对象中找到。 |

## 放行前必须处理

1. **P0-1**：切开信封错误与有合法命令 ID 的业务拒绝。保留原命令 ID 和解析失败原因送监测任务，避免非法数值被丢弃或默认为有效值。分别查平台应答和设备终态，不能用前者代替后者。
2. **P0-4**：预留一个拒收槽不能保证每个过载信封都有响应。需要有界拒收 ID 队列与明确的上游背压/接收边界；不能只增加计数器。验收需核对突发信封的 ID 集合与平台回复集合。
3. **P0-10**：持续忙/失败时应有明确的停机失败状态、告警与受控恢复，不能无限等待；未确认无线资源释放时也不能直接并开 STA。另据 [WIFI_PROVISION_DESIGN.md:78](../docs/WIFI_PROVISION_DESIGN.md#L78)、[WIFI_PROVISION_DESIGN.md:218](../docs/WIFI_PROVISION_DESIGN.md#L218)，厂商 BSP 明文打印凭据风险未消除。本次只确认应用层未见口令外发，未独立复核 BSP 运行日志，生产网络不得据此放行。

## 独立验证证据

仅在 `opi:~/host-scratch/fw-int-audio/` 放白名单副本和产物。34/34 个编译或探针输入与本地 SHA-256 一致，使用示例三元组。首次交叉编译遇 MQTT 确认参数类型错误、签收函数未使用，且 `app_monitor_mqtt_idle` 只引用未定义；并行返工后重新同步、编译得到以下结果。

| 编译源 | SHA-256 | exit | 警告 | .bss B |
|---|---|---:|---:|---:|
| [app_monitor.c:1](../firmware/app_monitor.c#L1) | `04bfed370dedecf2e40813b599351696855ba0732bffc60255a58f21aab2bdb5` | 0 | 0 | 3948 |
| [iot_mqtt.c:1](../firmware/iot_mqtt.c#L1) | `51df824917b11e9fbfec95150642a9b900fe4978972bda8963f6b426fcb64de1` | 0 | 0 | 7496 |
| [sensor_drv.c:1](../firmware/sensor_drv.c#L1) | `1297878e31927f8ab2119469d4ef3d06851aee4d660a44dd7e5b97951e7aea41` | 0 | 0 | 96 |
| [provision_service.c:1](../firmware/provision_service.c#L1) | `1969fda402beb124a9e344211720f525e3493acba49aa9232c1dcb4a5e021dca` | 0 | 0 | 8112 |

从 C8 的 Ninja 读取 defines、include_dirs 和 cflags，按 OUT 还原 -I，排除旧 C8 示例目录，保留 -D/-m*，由同一工具链只读引入 SDK 配置。等价复跑命令：

```sh
set -e
cd ~/host-scratch/fw-int-audio
SDK=$HOME/ohos-nlef407/openharmony-v4.0-release
OUT=$SDK/out/nlef407/nlef407
NINJA=$OUT/obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.ninja
export PATH=$HOME/ohos-nlef407/env/bin:$HOME/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin:$PATH
flags=$(python3 - "$OUT" "$NINJA" <<'PY'
import sys, shlex, pathlib
out=pathlib.Path(sys.argv[1]); cfg=pathlib.Path(sys.argv[2]).read_text().splitlines()
args=[]
for line in cfg:
    if not line.startswith(("defines = ","include_dirs = ","cflags = ")): continue
    for arg in shlex.split(line)[2:]:
        if arg.startswith("-I") and "C8_coldchain" not in arg: args.append("-I"+str((out/arg[2:]).resolve()))
        if arg.startswith(("-D","-m")): args.append(arg)
print(" ".join(dict.fromkeys(args)))
PY
)
for f in app_monitor iot_mqtt sensor_drv provision_service; do
  arm-none-eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude -Ialgo $flags -imacros "$OUT/config.h" -c "$f.c" -o "$f.o"
done
arm-none-eabi-ld -r app_monitor.o iot_mqtt.o sensor_drv.o provision_service.o -o rereview.o
arm-none-eabi-nm -g --defined-only rereview.o
arm-none-eabi-nm -u rereview.o
arm-none-eabi-nm -S -t d iot_mqtt.o
```

Arm GNU 14.2.1：四个模块 `-Werror` 分别退出 0、stderr 空，`ld -r` 与 `nm` 退出 0。合并对象有 61 个全局 T 符号；下列三个头的 56 个函数均命中，未再发现缺定义。另有 138 个外部 U 符号属于这四个对象之外的依赖；部分链接不能替代整机链接。

### 附加主机桩（本次临时验证）

用 `gcc -std=c99 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections -I. -Iinclude -Ialgo -Istubs -x c -` 从标准输入编译四组小桩；前两组包含原实现，后两组抽取原判定函数、链接相应纯 C 模块。以下为实测，不是五组回归套件；探针 exit 0 意味着观察成立，**包括复现缺陷**。

- MQTT：非法值 7/7 `decode=-1`、合法对照 1/1 `decode=0`，均解析得到外层 ID；五不同 ID 突发 `queued=4 dropped=1`，第 4 槽 `reject=1`。exit 0。
- 监测：静音、LED 续租、失败/过期/边界播放、纯回执省略测量、旧代次确认、重连丢弃缓存、倾角注入。`monitor probes ok: version=2, volume=27, roll=60.000`，exit 0。
- NFC/EEPROM：`NFC current ownership ok; candidate other ID=1; identical EEPROM writes=0; changed seq=2`，exit 0。前者区分已有标签与待写候选。
- 配网：`AP two sessions distinct; wrap deadline expired; AP close busy=100, ap_active=1`，exit 0。未输出实际会话口令。

## 逐项公开符号比对

按头文件原型与对应 C 中非 static 定义逐个核对，再以合并对象 `nm` 导出表核对名字。

### `app_monitor`：22/22

| 符号 | 头文件声明 | 源文件定义 |
|---|---|---|
| `app_monitor_init` | [app_monitor.h:73](../firmware/app_monitor.h#L73) | [app_monitor.c:771](../firmware/app_monitor.c#L771) |
| `app_monitor_deinit` | [app_monitor.h:74](../firmware/app_monitor.h#L74) | [app_monitor.c:809](../firmware/app_monitor.c#L809) |
| `app_monitor_task` | [app_monitor.h:77](../firmware/app_monitor.h#L77) | [app_monitor.c:870](../firmware/app_monitor.c#L870) |
| `app_monitor_get_telemetry` | [app_monitor.h:80](../firmware/app_monitor.h#L80) | [app_monitor.c:910](../firmware/app_monitor.c#L910) |
| `app_monitor_get_thresholds` | [app_monitor.h:81](../firmware/app_monitor.h#L81) | [app_monitor.c:920](../firmware/app_monitor.c#L920) |
| `app_monitor_now_ms` | [app_monitor.h:84](../firmware/app_monitor.h#L84) | [app_monitor.c:86](../firmware/app_monitor.c#L86) |
| `app_monitor_submit_cmd` | [app_monitor.h:85](../firmware/app_monitor.h#L85) | [app_monitor.c:167](../firmware/app_monitor.c#L167) |
| `app_monitor_peek_post` | [app_monitor.h:95](../firmware/app_monitor.h#L95) | [app_monitor.c:208](../firmware/app_monitor.c#L208) |
| `app_monitor_peek_state` | [app_monitor.h:96](../firmware/app_monitor.h#L96) | [app_monitor.c:199](../firmware/app_monitor.c#L199) |
| `app_monitor_post_sent` | [app_monitor.h:97](../firmware/app_monitor.h#L97) | [app_monitor.c:219](../firmware/app_monitor.c#L219) |
| `app_monitor_format_post` | [app_monitor.h:98](../firmware/app_monitor.h#L98) | [app_monitor.c:829](../firmware/app_monitor.c#L829) |
| `app_monitor_mqtt_begin` | [app_monitor.h:101](../firmware/app_monitor.h#L101) | [app_monitor.c:103](../firmware/app_monitor.c#L103) |
| `app_monitor_mqtt_pause_requested` | [app_monitor.h:102](../firmware/app_monitor.h#L102) | [app_monitor.c:115](../firmware/app_monitor.c#L115) |
| `app_monitor_mqtt_end` | [app_monitor.h:103](../firmware/app_monitor.h#L103) | [app_monitor.c:123](../firmware/app_monitor.c#L123) |
| `app_monitor_mqtt_idle` | [app_monitor.h:104](../firmware/app_monitor.h#L104) | [app_monitor.c:134](../firmware/app_monitor.c#L134) |
| `app_monitor_cmd_lock` | [app_monitor.h:107](../firmware/app_monitor.h#L107) | [app_monitor.c:936](../firmware/app_monitor.c#L936) |
| `app_monitor_cmd_buzzer` | [app_monitor.h:108](../firmware/app_monitor.h#L108) | [app_monitor.c:946](../firmware/app_monitor.c#L946) |
| `app_monitor_set_temp_min` | [app_monitor.h:109](../firmware/app_monitor.h#L109) | [app_monitor.c:956](../firmware/app_monitor.c#L956) |
| `app_monitor_set_temp_max` | [app_monitor.h:110](../firmware/app_monitor.h#L110) | [app_monitor.c:969](../firmware/app_monitor.c#L969) |
| `app_monitor_set_tilt_max` | [app_monitor.h:111](../firmware/app_monitor.h#L111) | [app_monitor.c:982](../firmware/app_monitor.c#L982) |
| `app_monitor_consume_report_flag` | [app_monitor.h:114](../firmware/app_monitor.h#L114) | [app_monitor.c:992](../firmware/app_monitor.c#L992) |
| `app_monitor_debug_inject` | [app_monitor.h:117](../firmware/app_monitor.h#L117) | [app_monitor.c:1001](../firmware/app_monitor.c#L1001) |

### `provision_service`：14/14

| 符号 | 头文件声明 | 源文件定义 |
|---|---|---|
| `provision_service_init` | [provision_service.h:22](../firmware/provision_service.h#L22) | [provision_service.c:239](../firmware/provision_service.c#L239) |
| `provision_service_boot_connect` | [provision_service.h:23](../firmware/provision_service.h#L23) | [provision_service.c:414](../firmware/provision_service.c#L414) |
| `provision_service_connected` | [provision_service.h:24](../firmware/provision_service.h#L24) | [provision_service.c:278](../firmware/provision_service.c#L278) |
| `provision_service_wait_connected` | [provision_service.h:25](../firmware/provision_service.h#L25) | [provision_service.c:299](../firmware/provision_service.c#L299) |
| `provision_service_tick` | [provision_service.h:26](../firmware/provision_service.h#L26) | [provision_service.c:367](../firmware/provision_service.c#L367) |
| `provision_service_start` | [provision_service.h:27](../firmware/provision_service.h#L27) | [provision_service.c:828](../firmware/provision_service.c#L828) |
| `provision_service_stop` | [provision_service.h:28](../firmware/provision_service.h#L28) | [provision_service.c:837](../firmware/provision_service.c#L837) |
| `provision_service_active` | [provision_service.h:29](../firmware/provision_service.h#L29) | [provision_service.c:271](../firmware/provision_service.c#L271) |
| `provision_service_get_status` | [provision_service.h:30](../firmware/provision_service.h#L30) | [provision_service.c:259](../firmware/provision_service.c#L259) |
| `provision_service_config` | [provision_service.h:31](../firmware/provision_service.h#L31) | [provision_service.c:285](../firmware/provision_service.c#L285) |
| `provision_service_has_config` | [provision_service.h:32](../firmware/provision_service.h#L32) | [provision_service.c:294](../firmware/provision_service.c#L294) |
| `provision_service_nfc_restore` | [provision_service.h:33](../firmware/provision_service.h#L33) | [provision_service.c:168](../firmware/provision_service.c#L168) |
| `provision_service_nfc_request_signoff` | [provision_service.h:35](../firmware/provision_service.h#L35) | [provision_service.c:186](../firmware/provision_service.c#L186) |
| `provision_service_nfc_signoff_result` | [provision_service.h:38](../firmware/provision_service.h#L38) | [provision_service.c:197](../firmware/provision_service.c#L197) |

### `sensor_drv`：20/20

| 符号 | 头文件声明 | 源文件定义 |
|---|---|---|
| `sensor_drv_init` | [sensor_drv.h:27](../firmware/sensor_drv.h#L27) | [sensor_drv.c:710](../firmware/sensor_drv.c#L710) |
| `sensor_drv_deinit` | [sensor_drv.h:28](../firmware/sensor_drv.h#L28) | [sensor_drv.c:740](../firmware/sensor_drv.c#L740) |
| `sht3x_read` | [sensor_drv.h:35](../firmware/sensor_drv.h#L35) | [sensor_drv.c:225](../firmware/sensor_drv.c#L225) |
| `lis2dh12_read_g` | [sensor_drv.h:39](../firmware/sensor_drv.h#L39) | [sensor_drv.c:321](../firmware/sensor_drv.c#L321) |
| `nfc_read_user` | [sensor_drv.h:43](../firmware/sensor_drv.h#L43) | [sensor_drv.c:355](../firmware/sensor_drv.c#L355) |
| `nfc_poll_unlock` | [sensor_drv.h:46](../firmware/sensor_drv.h#L46) | [sensor_drv.c:514](../firmware/sensor_drv.c#L514) |
| `sensor_drv_nfc_clear_record` | [sensor_drv.h:48](../firmware/sensor_drv.h#L48) | [sensor_drv.c:526](../firmware/sensor_drv.c#L526) |
| `nfc_clear_user` | [sensor_drv.h:49](../firmware/sensor_drv.h#L49) | [sensor_drv.c:544](../firmware/sensor_drv.c#L544) |
| `sensor_drv_nfc_write_record` | [sensor_drv.h:52](../firmware/sensor_drv.h#L52) | [sensor_drv.c:483](../firmware/sensor_drv.c#L483) |
| `buzzer_init` | [sensor_drv.h:55](../firmware/sensor_drv.h#L55) | [sensor_drv.c:552](../firmware/sensor_drv.c#L552) |
| `buzzer_set` | [sensor_drv.h:56](../firmware/sensor_drv.h#L56) | [sensor_drv.c:578](../firmware/sensor_drv.c#L578) |
| `buzzer_get` | [sensor_drv.h:57](../firmware/sensor_drv.h#L57) | [sensor_drv.c:598](../firmware/sensor_drv.c#L598) |
| `led_init` | [sensor_drv.h:60](../firmware/sensor_drv.h#L60) | [sensor_drv.c:606](../firmware/sensor_drv.c#L606) |
| `led_warm_set` | [sensor_drv.h:61](../firmware/sensor_drv.h#L61) | [sensor_drv.c:613](../firmware/sensor_drv.c#L613) |
| `led_blue_set` | [sensor_drv.h:62](../firmware/sensor_drv.h#L62) | [sensor_drv.c:630](../firmware/sensor_drv.c#L630) |
| `fan_set` | [sensor_drv.h:63](../firmware/sensor_drv.h#L63) | [sensor_drv.c:619](../firmware/sensor_drv.c#L619) |
| `key0_is_pressed` | [sensor_drv.h:64](../firmware/sensor_drv.h#L64) | [sensor_drv.c:636](../firmware/sensor_drv.c#L636) |
| `key1_is_pressed` | [sensor_drv.h:65](../firmware/sensor_drv.h#L65) | [sensor_drv.c:646](../firmware/sensor_drv.c#L646) |
| `oled_init` | [sensor_drv.h:68](../firmware/sensor_drv.h#L68) | [sensor_drv.c:653](../firmware/sensor_drv.c#L653) |
| `oled_show_line` | [sensor_drv.h:70](../firmware/sensor_drv.h#L70) | [sensor_drv.c:659](../firmware/sensor_drv.c#L659) |

## UNTESTED

真实 MQTT/Alink 回执及并发压力、ESP 热点实际加密与超时释放、厂商串口脱敏、NFC/EEPROM 实物写入及掉电、I²C 总线竞争、DMA 出声与精确起播时刻、OLED 遮挡时序、整机链接和运行水位。

VERDICT: FAIL
