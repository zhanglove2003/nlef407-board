# NLEF407 整机构建与主机回归

**PASS** · opi 时间 2027-01-01（UTC+08:00）。示例配置整机增量构建退出 0，BIN **574660 字节**；主机 5/5 组、548/548 项通过，编译警告 0。OHOS 构建框架另有 4 条警告，见下方原文。未烧录。

## 输入与隔离

- 20:16:36 预检：SSH 连接池直达 `opi`（Linux aarch64），磁盘可用 126G，按设备号与 inode 核对 `.build.lock` 持锁数 0；`C8_coldchain` 与 `input/firmware` 同一目录。
- [构建脚本](../tools/toolchain/opi_build_nlef407.sh) 与远端入口 `~/ohos-nlef407/build.sh`（指向 `input/tools/toolchain/opi_build_nlef407.sh`）构建前后 SHA-256 一致：`46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。
- 真实凭据头 `device_triples.h`：基线 **不存在**（无 SHA-256），同步后、构建后仍不存在。只使用示例头，不同步真实凭据，不删除远端文件。
- 本机无 rsync。SSH 连接池仅传白名单到 `~/host-scratch/fw-build-host/stage/`，再由 opi 的 rsync 3.2.7 以 `-rci --files-from=-` 分发，不使用 `--delete`。20:17:56 两次 rsync 均退出 0，逐文件 SHA-256 与本地相同。
- 锁内同步到 `~/ohos-nlef407/input/firmware/`：51 项（新增 33、更新 10、不变 8）。仅 [BUILD.gn](../firmware/BUILD.gn)、顶层与 `algo/`、`include/` 下业务 C/H、示例头及 `host_test/test_algo.c`；排除其余主测、桩和旧产物。构建后复核 51/51。
- 独立主测目录 `~/host-scratch/fw-build-host/test/`：65 项固件输入（含 5 个主测和 10 个桩头），另有 [音频向量](../protocol/audio/vectors/) 7 BIN + 1 JSON 放在 `vectors/`。73/73 校验通过。
- 清单指纹（相对路径按字节序，主测先固件再向量；`sha256sum <逐项路径> | sha256sum`）：整机 `d725e77096807f752e583ef05b2ac4854cb792fdd528357fd67cbbac499eeac1`，主测 `b1bd6f5bd3b51f20f57525d8f58fb81e85dffb18684f32b53a1484b76815b9f5`。

## 整机门禁 · 20:18:09–20:18:21

在 opi 上运行。先等待空锁，再由脚本自身对同一锁执行 `flock -n 9`，持锁覆盖整个构建和校验；不能把脚本嵌套在同一外锁中。若等待后被其他构建抢占，脚本会非零退出。

```bash
set -euo pipefail
cd ~/ohos-nlef407
flock -w 900 .build.lock true
./build.sh 2>&1 | tee ~/host-scratch/fw-build-host/build.log
```

- `build.sh`、`tee` 均退出 0，日志 18207 字节。Arm GCC 14.2.1；`nlef407@newland`、`OHOS_Image` 和 `build_kernel_image`，Ninja 45/45。内置算法测试 `==== SUMMARY: PASS=88 FAIL=0 ====`。
- 对照 GN，`ninja -t targets all`、两目标的 `ninja -t commands` 和非空对象各匹配 23/23；实际重编 21 个（含全部 16 个新增模块），复用未变的 `algo_core`、`aliyun_auth`。
- 产物位于 `~/ohos-nlef407/openharmony-v4.0-release/out/nlef407/nlef407/`。

| 校验 | 结果 |
| --- | --- |
| 非空产物（字节） | PASS：ELF 799988、BIN 574660、HEX 1616425、MAP 1633424 |
| 未定义符号 | PASS：`arm-none-eabi-nm -u` 为 0 行 |
| 必需符号 | PASS 6/6：`LOS_Start`、`ColdChainEntry`、`app_monitor_init`、`sensor_drv_init`、`iot_mqtt_start`、`ColdChainVoiceCmd` |
| HEX 回转 BIN | PASS：`objcopy` 后 `cmp` 逐字节相同 |
| Flash 与初始 SP | PASS：574660 ≤ 1048576；`SP=0x20020000` 在 SRAM 界内，8 字节对齐 |
| reset | PASS：`reset=0x80382b5`，Thumb 位为 1，去掉该位后在镜像范围内 |
| SHA-256 | PASS：`sha256sum -c SHA256SUMS` 4/4；本次 BIN `1e1686a725039819af7c40253ad83ae8aaef120dd017e026857a48dd0c4c48b2` |

`arm-none-eabi-size`（字节）：text 571296、data 3356、bss 156740。按段复核，bss 汇总包含 `.ccmram` 61460、`.bss` 93740 和 `._user_heap_stack` 1540；不能视为同一 SRAM 区的占用或运行时栈水位。

### 构建诊断

编译、链接错误：无。OHOS 框架警告原文（仅去 ANSI 颜色）：

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS WARNING] Failed to find ccache, ccache disabled.
```

## 独立主机门禁 · 20:18:47–20:18:50

opi GCC 11.4.0。分别记录编译和运行退出码；每组编译日志 0 字节。配网使用模拟回调，不链接依赖板端 SDK 的 Wi-Fi 管理层；板端适配层已参与上面的整机交叉编译。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=64 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

构建入口只内置算法测试。其远端脚本在允许同步的固件目录之外，且 SDK 快照不含其余四组测试、桩与向量，故保持两端脚本一致，另在隔离目录执行下列门禁。20:19:30–20:19:34 再编译复跑退出 0；任一编译或运行失败，或 SUMMARY 缺失、重复、零通过、非零失败均会中止。

```bash
set -euo pipefail
cd ~/host-scratch/fw-build-host/test
check() {
    local name=$1
    shift
    gcc -std=c99 -Wall -Wextra -Werror "$@" -o "$name"
    "./$name" | awk -v t="$name" '
        /SUMMARY:/ { count++; print t, $0 }
        /^==== SUMMARY: PASS=[1-9][0-9]* FAIL=0 ====$/ { ok++ }
        END { exit (count == 1 && ok == 1 ? 0 : 1) }'
}
check test_algo -O0 -Ialgo host_test/test_algo.c algo/algo_core.c algo/aliyun_auth.c -lm
check test_display -O2 -I. -Iinclude -Istubs host_test/test_display.c oled_fb.c avatar.c display.c
check test_audio -O2 -I. -Iinclude host_test/test_audio.c ima_adpcm.c audio_stream.c audio_arbiter.c stream_client.c -lm
check test_provision -O2 -I. -Iinclude host_test/test_provision.c nfc_ndef.c config_store.c portal.c provisioning.c
check test_console -O2 -I. -Iinclude host_test/test_console.c cmd_meta.c device_ctrl.c -lm
```

## 验证边界

本次不是冷构建，也不替代[实板回归](CODE-MAP.md#L116-L122)。未实测烧录启动、任务栈和堆峰值、OLED 时序与采样抖动、NFC/RF 竞争及掉电、KEY1 与热点配网、真实云端回执、音频实时播放与报警抢占。

## 返工复验 · rv-fw 11 项 P0 · 2027-01-01 20:28–20:30（opi，UTC+08:00）

**FAIL：整机链接失败。** `app_monitor_mqtt_idle` 有声明、无定义，3 处调用无法解析。独立主测 5/5、556/556 通过，但不覆盖这个整机接线错误。上轮 PASS 和 574660 字节 BIN 不可用于本轮验收。

### 本轮输入与构建

- 20:28:14 预检：磁盘可用 126G，锁持有者 0，远端入口与本地[脚本](../tools/toolchain/opi_build_nlef407.sh) SHA-256 均为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。真实凭据头基线不存在（无散列），同步后、构建后仍不存在。
- 20:28:37 锁内 rsync：50 个白名单文件，9 个更新、41 个未变；排除真实头、桩、全部主测和旧产物。原有 `host_test/test_algo.c` 与本地 SHA-256 相同，未覆盖。整机输入核对 51/51，独立主测输入 73/73。
- 同上轮口径的清单指纹：整机 `a919c37afb4827a94d0420e5a674ee995c85bcbf4164141abd33d17f97e4f4de`；主测 `4e8eab092845089f64520a2931dc1e37787cf53fdaffaa9bdec4f1d9bc104449`。
- 20:28:58–20:29:08 在 opi 上执行 `cd ~/ohos-nlef407 && flock -w 900 .build.lock true && ./build.sh`，由脚本自身持锁。内置算法 `==== SUMMARY: PASS=88 FAIL=0 ====`；GN 对象与链接输入均为 23/23，重编 5 个业务对象。Ninja 27/29 在 `LINK obj/kernel/liteos_m/bin/liteos` 失败。
- ld 退出 1，hb 错误码 4000。SSH 工具返回的长 JSON 在 32000 字符处解析失败，未取得脚本外层精确退出码。已分段取回 `~/host-scratch/fw-build-host/rv-fw-p0/build.log`（54189 字节），SHA-256 与远端相同：`4cd52b4e10e4cd8cc69bd69d8716bcb8a7a2d5272593fe211ac6c88a3d4d6558`。
- 未生成本轮 BIN；ELF、BIN、HEX 仍为 20:18:20 旧文件。未执行镜像非空、未定义符号清零、6 个必需符号、HEX 回转、Flash、SP、reset 及产物 SHA 校验。

### MQTT 监测生命周期模块：错误与警告

- [声明 app_monitor.h:104](../firmware/app_monitor.h#L104)。本轮本地 C 源只有 3 处调用，`arm-none-eabi-nm -A` 仅在两个对象中发现 `U app_monitor_mqtt_idle`，没有定义。
- 调用：[ColdChainExit:62](../firmware/app_main.c#L62)、[app_monitor_init:763](../firmware/app_monitor.c#L763)、[app_monitor_deinit:800](../firmware/app_monitor.c#L800)。链接器只给段偏移，行号按本轮源文件核对。需由监测模块补齐符合关闭语义的实现后重建。

以下是 3 条 OHOS 警告、1 条 ld 警告及链接器错误原文（去 ANSI 颜色）；无 C 编译错误。

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS ERROR] /home/orangepi/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin/../lib/gcc/arm-none-eabi/14.2.1/../../../../arm-none-eabi/bin/ld: warning: obj/kernel/liteos_m/unstripped/bin/liteos has a LOAD segment with RWX permissions
[OHOS ERROR] /home/orangepi/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin/../lib/gcc/arm-none-eabi/14.2.1/../../../../arm-none-eabi/bin/ld: obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.app_main.o: in function `ColdChainExit':
[OHOS ERROR] app_main.c:(.text.ColdChainExit+0x8): undefined reference to `app_monitor_mqtt_idle'
[OHOS ERROR] /home/orangepi/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin/../lib/gcc/arm-none-eabi/14.2.1/../../../../arm-none-eabi/bin/ld: obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.app_monitor.o: in function `app_monitor_init':
[OHOS ERROR] app_monitor.c:(.text.app_monitor_init+0xa): undefined reference to `app_monitor_mqtt_idle'
[OHOS ERROR] /home/orangepi/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin/../lib/gcc/arm-none-eabi/14.2.1/../../../../arm-none-eabi/bin/ld: obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.app_monitor.o: in function `app_monitor_deinit':
[OHOS ERROR] app_monitor.c:(.text.app_monitor_deinit+0x4): undefined reference to `app_monitor_mqtt_idle'
[OHOS ERROR] collect2: error: ld returned 1 exit status
```

### 隔离主测 · 20:29:29–20:29:33

在 `~/host-scratch/fw-build-host/rv-fw-p0/test/` 使用 GCC 11.4.0、`-std=c99 -Wall -Wextra -Werror` 及上轮各组参数重新编译并运行，逐组检查唯一 SUMMARY。配网比上轮增加 8 项。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=72 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

未烧录、未做实板回归、栈水位和真实设备联网验证。

## MQTT 关闭态修复后复验 · 2027-01-01 20:34–20:35（opi，UTC+08:00）

**PASS**：已解除上轮链接阻塞。本轮生成新 BIN **577868 字节**，整机退出 0，五组主测 556/556 通过。

- 20:34:41 预检：可用 126G、锁持有者 0。远端入口与本地[构建脚本](../tools/toolchain/opi_build_nlef407.sh) SHA-256 均为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。真实凭据头在预检、同步后、构建后均不存在，使用示例配置。
- 20:35:01–20:35:02 锁内 rsync 50 项白名单，更新 [app_monitor.c](../firmware/app_monitor.c)、[iot_mqtt.c](../firmware/iot_mqtt.c)、[provision_service.c](../firmware/provision_service.c)。排除真实头、桩、全部主测和旧产物。复用的算法测试及各服务头均与本地一致；整机输入核对 51/51，隔离主测 73/73。
- 同上轮口径的清单指纹：整机 `6c3f67bba2a644876cfe4ed27589dc78d9c9675c2d11a773afd1004bc375d7c7`；主测 `146e38b3c6d53675849fd5682e820782c00cb4d53bcff6fabc08f53689cf1b09`。
- 20:35:19–20:35:31 在 opi 执行 `cd ~/ohos-nlef407 && flock -w 900 .build.lock true && ./build.sh`（脚本内部持锁），退出码 0。Ninja 27/27，重编上述 3 个对象；两目标命令与 GN 对照 23/23，非空对象 23/23。内置算法测试 `==== SUMMARY: PASS=88 FAIL=0 ====`。
- 构建日志 `~/host-scratch/fw-build-host/rv-fw-idle/build.log`，16069 字节，SHA-256 `fdaf6563db39b2c65801c435644455aea0ce4b6831c50cbf6b2bc890ba24c1b8`。

### 镜像校验

| 项目 | 结果 |
| --- | --- |
| 新产物 | PASS，20:35:29 生成：ELF 805184 B、BIN 577868 B、HEX 1625467 B、MAP 1636646 B |
| 符号 | PASS，未定义 0，原必需符号 6/6；另核实 `08040554 T app_monitor_mqtt_idle`、`08044090 T iot_mqtt_worker_alive` |
| HEX、Flash、SP、reset | PASS，HEX 回转 BIN 逐字节相同，577868 ≤ 1048576，`SP=0x20020000` 对齐且在界内，`reset=0x80382b5` 为有效镜像内 Thumb 地址 |
| SHA-256 | PASS，4/4；新 BIN `2edf4177769b14000520011d42893392247bc239c7efe4b16b00fe0e3b7fd26a` |

静态尺寸（字节）：text 574504、data 3356、bss 157052（含 `.ccmram` 61460、`.bss` 94052 和 `._user_heap_stack` 1540）。

### 主机回归与诊断

20:35:31–20:35:34 在 `~/host-scratch/fw-build-host/rv-fw-idle/test/` 以首轮所列命令和 GCC 11.4.0 重新编译、运行并检查每组唯一 SUMMARY。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=72 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

编译、链接错误：无。OHOS 框架警告原文（仅去 ANSI 颜色）：

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS WARNING] Failed to find ccache, ccache disabled.
```

本轮为增量构建，未烧录。实板 MQTT 退出与资源释放时序、栈水位、配网、屏显、音频及真实设备联网仍待验证。

## P0-10 配网最终复验 · 2027-01-01 20:38–20:41（opi，UTC+08:00）

**PASS**：重新运行整机门禁并重编全部主测。Ninja 24/24，整机退出 0，新 BIN **577868 字节**；5 组 **556/556** 项通过。最终 BIN SHA-256：`d550a1befeaa6bfc138b72b47948bca95c12df48e35b8fb54b7d80fc998c3de9`。

### 快照与整机门禁

- 20:38:20 预检：磁盘可用 126G，构建锁持有者 0；本地[脚本](../tools/toolchain/opi_build_nlef407.sh)和远端入口 SHA-256 均为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。真实凭据头基线不存在（无散列），同步后和构建后仍不存在。
- [配网服务](../firmware/provision_service.c) 857 行，SHA-256 `1969fda402beb124a9e344211720f525e3493acba49aa9232c1dcb4a5e021dca`；[服务头](../firmware/provision_service.h) 40 行，SHA-256 `9b67e34603a6d1b1b2a74b9cee4b2ba64e5d82443cc079cb3dc33d0e9992f121`。与交接版本、20:35 构建快照一致。
- 20:38:44 锁内 rsync 50 项，退出 0，内容差异 0；排除真实头、桩、全部主测及旧产物。复用已有算法测试；整机输入 51/51、隔离主测输入 73/73 散列核对通过，清单指纹与 20:35 记录相同。
- 20:38:44–20:38:56 在 opi 执行 `cd ~/ohos-nlef407 && flock -w 900 .build.lock true && ./build.sh`（脚本内部持锁），退出 0。算法内检 `==== SUMMARY: PASS=88 FAIL=0 ====`。两目标命令与 GN 清单及非空对象均匹配 23/23；增量构建复用业务对象，22/24 重新链接，24/24 生成镜像。
- 构建日志 `~/host-scratch/fw-build-host/final-p0-10/build.log`，15706 字节，SHA-256 `dffde45b457f36b26d153de64de78228d05fe131ee76a196bff51f10452cf6a8`。
- 20:38:54–20:38:55 产出 ELF 805184 B、BIN 577868 B、HEX 1625467 B、MAP 1636646 B。SHA-256 清单 4/4 通过；镜像包含构建时间，以上方本轮 BIN 散列为准。
- 未定义符号 0，必需符号 6/6；另核实 `app_monitor_mqtt_idle` 和 `iot_mqtt_worker_alive` 均为已定义符号。HEX 回转 BIN 逐字节一致，Flash 容量合规，`SP=0x20020000` 对齐且在界内，`reset=0x80382b5` 为有效镜像内 Thumb 地址。

### 五组主测及诊断

20:41:08–20:41:12 在 `~/host-scratch/fw-build-host/final-p0-10/test/` 用 GCC 11.4.0、`-std=c99 -Wall -Wextra -Werror` 和首轮各组参数重新编译并运行。每组编译日志 0 字节，唯一 SUMMARY 校验均通过。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=72 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

编译、链接错误：无。OHOS 框架警告原文（仅去 ANSI 颜色）：

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS WARNING] Failed to find ccache, ccache disabled.
```

未烧录。配网主测使用模拟回调，不能代替实板 AP 会话口令、IP、600000 ms 超时与异步签收验证；BSP 明文日志风险仍待处理。EEPROM、NFC、栈水位与真实设备联网未实测。

## AP 关闭持续忙修复后复验 · task-33 · 2027-01-01 20:45–20:46（opi，UTC+08:00）

**PASS**：Ninja 26/26，整机退出 0，新 BIN **578708 字节**，SHA-256 `bbd22902b392016a4c21280b4acd046cc4bc668936921d176424b558d4da4ecb`。五组主机回归 **556/556** 通过。仅对应以下快照，取代 20:38 版镜像。

- 20:45:12 预检：磁盘可用 126G，锁持有者 0；本地[构建脚本](../tools/toolchain/opi_build_nlef407.sh)及远端入口 SHA-256 同为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。真实凭据头基线、同步后及构建后均不存在。
- 20:45:36 锁内 rsync 50 项白名单，退出 0，排除真实头、桩、全部主测和旧产物。2 个更新并重编的源文件如下；其余 48 个不变。
  - [配网服务](../firmware/provision_service.c) 887 行：`18405bdda546cfc5993ce5f5eca8ee53f7d7199a1ba6230abf04d695361a0643`。
  - [MQTT](../firmware/iot_mqtt.c)：`a5f96ae8b1b97e5410e776ee6925c8cb35d115fc0a818ada25c21bb9cc2beabf`。
- 整机输入（含复用的算法测试）51/51、主测输入 73/73 核对通过。清单 SHA-256 分别为 `db678cc465d2dd7c375f3030cc7cfabdc7230872df68e88304b35354ad2e69d5`、`47c817982dcb48959f46bd1b1a45cf7b0e34bc4d03eb8bdc84046f1026f30eab`。
- 20:45:36–20:45:47 在 opi 运行 `cd ~/ohos-nlef407 && flock -w 900 .build.lock true && ./build.sh`（脚本内部持锁）。GN 与 Ninja 命令及非空对象 23/23，内置算法 `==== SUMMARY: PASS=88 FAIL=0 ====`。
- 运行日志 `~/host-scratch/fw-build-host/task-33-ap-stop/build.log`，15949 字节，SHA-256 `d9d44df7ecdb69b92e86d52a3e4e1405a2a563068309616bbaa2f361282b8415`。
- 20:45:46 生成 ELF 805236 B、BIN 578708 B、HEX 1627810 B、MAP 1637299 B。未定义符号 0、必需符号 6/6、HEX 回转逐字节一致、Flash 容量合规、SP `0x20020000` 对齐且在界内、reset `0x80382b5` 是镜像内 Thumb 地址、SHA-256 清单 4/4。

20:46:18–20:46:22 在 `~/host-scratch/fw-build-host/task-33-ap-stop/test/` 以首轮 GCC 11.4.0 `-Wall -Wextra -Werror` 参数重编运行，唯一 SUMMARY 校验通过。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=72 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

编译、链接错误：无。OHOS 框架警告原文（仅去 ANSI 颜色）：

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS WARNING] Failed to find ccache, ccache disabled.
```

未烧录。未实测 AP 持续忙与恢复、真实设备网络、EEPROM、NFC、栈水位；BSP 明文日志风险未消除。后续如有并行源码变更，需按新快照重验。

## MQTT 与 AP 合流最终复验 · task-32 / task-33 · 2027-01-01 20:49–20:51（opi，UTC+08:00）

**PASS**：整机退出 0，Ninja 24/24，五组主测 556/556 通过。最终 BIN **578708 字节**，SHA-256 `6a62b4e7ffe15c06997cd04071053e60a7cba408890032ad824d0d9ead44be13`。镜像嵌入构建时间，交付以本轮散列为准。

- 20:49:39 预检：磁盘可用 126G、锁持有者 0。本地[构建脚本](../tools/toolchain/opi_build_nlef407.sh)与远端入口 SHA-256 均为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。真实凭据头基线不存在（无散列），同步后及构建后仍不存在。
- [MQTT](../firmware/iot_mqtt.c) SHA-256 `a5f96ae8b1b97e5410e776ee6925c8cb35d115fc0a818ada25c21bb9cc2beabf`；[配网服务](../firmware/provision_service.c) 仍为 887 行，SHA-256 `18405bdda546cfc5993ce5f5eca8ee53f7d7199a1ba6230abf04d695361a0643`。两者与 20:45 实际重编版本相同，未回退。
- 20:50:07 锁内 rsync 白名单 50 项，退出 0、更新 0；排除真实头、全部主测、桩及旧产物。原算法测试继续复用。整机输入 51/51、隔离主测输入 73/73 与本地逐项相同，两个清单指纹与上轮相同。
- 20:50:07–20:50:18 在 opi 运行 `cd ~/ohos-nlef407 && flock -w 900 .build.lock true && ./build.sh`，脚本自身持锁。内置算法 `==== SUMMARY: PASS=88 FAIL=0 ====`；GN 清单、Ninja 两目标命令和非空对象 23/23。增量构建复用业务对象，22/24 重新链接，24/24 生成镜像。
- 构建日志 `~/host-scratch/fw-build-host/final-task-32/build.log`，15706 字节，SHA-256 `d4326f206d978de5c21f167c710a0c25bf5b6a8a1cf41d26a0c16a436a0e35c2`。
- 20:50:16 生成 ELF 805236 B、BIN 578708 B、HEX 1627810 B、MAP 1637299 B。未定义 0、必需符号 6/6、HEX 回转 BIN 逐字节一致、Flash 容量合规、SP `0x20020000` 对齐且在界内、reset `0x80382b5` 为有效镜像内 Thumb 地址、SHA-256 清单 4/4。
- 整机 GN 的 MQTT 对象 `arm-none-eabi-size -A` 各 `.bss*` 合计 8961 B，拒收槽与两个索引为 448 + 4 + 4 = 456 B；不要把隔离编译的 7952 B 当作该对象总量。整机 ELF 的 `.bss` 段为 94524 B。

20:50:52–20:50:56 在 `~/host-scratch/fw-build-host/final-task-32/test/` 以 GCC 11.4.0 `-std=c99 -Wall -Wextra -Werror` 及首轮各组参数重编运行，分别核对唯一 SUMMARY。

| 主测 | 编译退出 | 运行退出 | 警告 | SUMMARY 原文 |
| --- | ---: | ---: | ---: | --- |
| test_algo | 0 | 0 | 0 | `==== SUMMARY: PASS=88 FAIL=0 ====` |
| test_display | 0 | 0 | 0 | `==== SUMMARY: PASS=118 FAIL=0 ====` |
| test_audio | 0 | 0 | 0 | `==== SUMMARY: PASS=58 FAIL=0 ====` |
| test_provision | 0 | 0 | 0 | `==== SUMMARY: PASS=72 FAIL=0 ====` |
| test_console | 0 | 0 | 0 | `==== SUMMARY: PASS=220 FAIL=0 ====` |

编译、链接错误：无。OHOS 框架警告原文（仅去 ANSI 颜色）：

```text
[OHOS WARNING] The target_cpu needs to be specified, default target_cpu=arm
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//device/board/newland/nlef407/liteos_m/drivers/mbedtls:mbedtls_static' failed!!!
[OHOS INFO] [0/0] WARNING:deps validation part_name: 'common', target: '//base/security/huks/interfaces/inner_api/huks_lite:huks_3.0_sdk', dep: '//base/hiviewdfx/hilog_lite/frameworks/mini:hilog_lite' failed!!!
[OHOS WARNING] Failed to find ccache, ccache disabled.
```

使用示例配置，未烧录。五组主测不包含实板 MQTT 拒收过载、AP 持续忙恢复、真实联网或栈水位验证。BSP 明文日志风险仍待处理。
