# NLEF407 编译环境核查笔记

## 整机编译前预检

采样：`2027-01-01T19:52:09+08:00`（opi 时钟）。只读核查，未同步、未编译、未运行测试或占用构建锁。以下为该时点的工作区与上次生成的 Ninja 清单，不是新固件的构建结果。

**结论：工具链可用，但远端仍是旧快照。** 计划新增的 16 个 C 文件尚未进入 GN；按当前脚本直接构建不能验收这四项功能。先收齐集成代码、登记源文件、按白名单同步，再由构建负责人在 opi 验证。

### 环境与输入

| 项目 | 核查结果 |
| --- | --- |
| 入口 | `ssh -o BatchMode=yes opi` 成功，Linux aarch64。以 `~/ohos-nlef407` 为根，`build.sh` 指向 `input/tools/toolchain/opi_build_nlef407.sh`，与[本地脚本](../tools/toolchain/opi_build_nlef407.sh) SHA-256 均为 `46d31fbbc1b18266c2b96c0937e5e8783a2e95282fa17783c5c02d7503052b42`。 |
| 磁盘与锁 | `df -h` 可用 126G；`lslocks` 与 `/proc/locks` 按文件标识核对，`~/ohos-nlef407/.build.lock` 存在但持锁数为 0。仅代表采样时状态，仍需保留脚本的 `flock -n`。 |
| 工具链 | 使用脚本第 14 行 PATH，Arm GCC 14.2.1、GN 2677、Ninja 1.10.1、GCC 11.4.0、Python 3.10.12；源码 `build/hb/main.py` 在位。 |
| 快照 | SDK `openharmony-v4.0-release` 中 `device/board/newland/nlef407/example/C8_coldchain` 与 `input/firmware` 同一目录。示例配置存在，真实凭据头不在远端快照中。 |
| SHA-256 比较 | `BUILD.gn`、顶层业务 C/H、示例头、`algo/` 与 `include/` 的 C/H、`host_test/test_*.c`：本地 53，远端 18；相同 18，修改 0，仅远端 0，仅本地 35（15 对 C/H、`font5x7.h` 和 4 个测试）。未读取真实凭据，未比较 README、桩或旧产物。 |

### GN 与 SDK 搜索路径

[BUILD.gn](../firmware/BUILD.gn) 的 `sources` 现列 7 个文件，与远端 7 条 C 编译规则一致。采样时本地尚缺 `audio_service.c` 和 `audio_service.h`。补齐后将以下行加到 `sources`，保留已有项；若并行集成已登记则不要重复添加。

```gn
    "oled_fb.c",
    "avatar.c",
    "display.c",
    "ima_adpcm.c",
    "audio_stream.c",
    "audio_arbiter.c",
    "stream_client.c",
    "audio_service.c",
    "nfc_ndef.c",
    "config_store.c",
    "portal.c",
    "provisioning.c",
    "wifi_manager.c",
    "provision_service.c",
    "cmd_meta.c",
    "device_ctrl.c",
```

SDK 相对路径：`out/nlef407/nlef407/obj/device/board/newland/nlef407/example/C8_coldchain/C8_coldchain.ninja`。第 2 行共 89 个 `-I`，前 3 个依次为模块根、`include`、`algo`。以下序号从 1 起，均已验证对应文件或目录存在。

| 核对项 | 顺序 | SDK 下的包含目录 |
| --- | ---: | --- |
| `oled.h` | 63 | `device/board/newland/nlef407/liteos_m/drivers/oled/include` |
| `esp_device.h` | 50 | `device/board/newland/nlef407/liteos_m/drivers/wifi/include` |
| `lwip/sockets.h` | 24、25 | `kernel/liteos_m/components/net/lwip-2.1/porting/include` 在 `third_party/lwip/src/include` 前；保留此顺序以支持 `#include_next`。 |
| `drivers/wifi/include` | 50 | 同 `esp_device.h`，已有独立 `-I`。 |
| `i2c_if.h` | 42 | `drivers/hdf_core/framework/include/platform` |

要求的 5 项无缺失。另有 `utils/native/lite/include` 和 `drivers/hdf_core/framework/include/core` 两个旧 `-I` 目录不存在，未影响上述解析。

对 16 个模块的 `.c/.h` 及字体头按精确文件名遍历 SDK，不跟随目录软链。未发现同名 `.c`；仅下列 2 个 `.h` 重名，均不在目标的 `-I` 或显式 `-isystem` 中。应用使用引号包含本模块头，无需改名或增加 SDK 搜索目录。

- `base/msdp/device_status/utils/ipc/include/stream_client.h`
- `foundation/communication/wifi/wifi/services/wifi_standard/wifi_framework/wifi_manage/wifi_manager.h`

### 主机测试缺口与最小建议

[现有脚本](../tools/toolchain/opi_build_nlef407.sh) 第 24–28 行仅编译、运行 `test_algo`，以下四项覆盖 **0/4**。建议保留算法自检，在进入 SDK 前调用一个主机测试函数，逐项用 `gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude` 从固件根编译 `host_test/test_<名称>.c` 和下列源文件。分别运行、记录 SUMMARY，任一非零即失败。

| 名称 | 同编译的源文件 | 额外要求 |
| --- | --- | --- |
| display | `oled_fb.c avatar.c display.c` | 只给此主机测试添加桩目录 `-I`；需 `oled.h` → `gpio_if.h` → `platform_if.h`。 |
| audio | `ima_adpcm.c audio_stream.c audio_arbiter.c stream_client.c` | 从含 `vectors/` 的父目录启动，需 [8 份向量](../protocol/audio/vectors/)（7 个 BIN 和 `expected_pcm.json`）。 |
| provision | `nfc_ndef.c config_store.c portal.c provisioning.c` | 用模拟回调；无需板端 `wifi_manager.c` 或服务层。 |
| console | `cmd_meta.c device_ctrl.c` | 在源文件之后链接 `-lm`。 |

当前远端没有上述四个测试、显示桩或音频向量。建议将主机专用测试、桩和向量放在独立的主机测试工作区，不让桩进入 GN 或 SDK；按[工具链约束](../docs/TOOLCHAIN_SETUP.md)只同步允许的固件输入。新镜像验收时应复查生成清单含全部新增对象、主机测试五组结果与脚本的镜像校验，不能以旧镜像成功代替。
