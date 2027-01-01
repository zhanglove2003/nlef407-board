# OpenHarmony 构建环境与 BSP 评估报告（`nlef407`）+ 交叉编译工具链落地

## 当前入口 · 香橙派编译机（2026-12-29 实测）

构建和测试均在 `opi`（`orangepi@MyOpi`，Ubuntu 22.04 ARM64）上执行。**禁止在本机 WSL 中编译或运行程序**。下方 12 月 28 日的 WSL 内容仅为历史记录。

登录香橙派后，运行 [构建脚本](../tools/toolchain/opi_build_nlef407.sh) 的远端入口。

```bash
~/ohos-nlef407/build.sh
```

- **更新代码**　脚本使用香橙派上的源码快照。修改本地工程后，用 SSH 连接池按原相对路径同步 `firmware/BUILD.gn`、顶层业务 `.c` 和 `.h`、`device_triples.example.h`、`algo/`、`include/` 和 `host_test/test_algo.c` 到 `/home/orangepi/ohos-nlef407/input/`。排除 `device_triples.h`、`stubs/` 和旧产物。板级目录 `example/C8_coldchain` 已链接到 `input/firmware`。本次只用示例凭据，未烧录或做真机联网验证。
- **编译环境**　使用厂商 `openharmony-v4.0-release.tar.gz`、源码内的 hb、Python 3.10 虚拟环境、适用于 AArch64 主机的 Arm GNU Toolchain 14.2.Rel1、[GN 2677](https://chrome-infra-packages.appspot.com/p/gn/gn/linux-arm64/+/NSGXw_T7pwzTF1jxxhXYpO-XuMjAbM-ksKc5OSCfTgIC) 和系统 Ninja 1.10.1。厂商 x86 工具保留为 `.vendor-x64`，远端副本的原工具路径链接到 ARM64 二进制。Ubuntu 22.04 的 GN 1000 低于项目要求的 1714。保留版本检查，复用 `tools/toolchain/patches/` 下的七份补丁和 `pthread.h.shim`。
- **构建范围**　针对 `nlef407@newland` 的 LiteOS-M，构建 `OHOS_Image` 和 `build_kernel_image`。不包含额外的 Linux 工具目标。日志中有 HUKS 对 mbedTLS 和 hilog 的依赖声明警告，未阻断固件链接。
- **输出目录**　`~/ohos-nlef407/openharmony-v4.0-release/out/nlef407/nlef407/` 中有 ELF、BIN、HEX、MAP 和 `SHA256SUMS`。日志位于 `~/ohos-nlef407/logs/`。固件嵌入构建时间，每次重编后使用当次的校验清单。
- **验证结果**　空输出目录构建 665/665 步通过（36 秒），增量构建 24/24 步通过（10 秒）。主机算法测试 88/88 通过。BIN 为 527,452 字节，HEX 回转 BIN 逐字节一致，未定义符号为 0。已检查内核、冷链入口、传感器、MQTT 和语音命令符号，以及栈顶和复位向量。

## 历史评估（2026-12-28）

> 写入范围：本报告只写 `tools/toolchain/`、`firmware/stubs/`、`docs/TOOLCHAIN_SETUP.md`；未修改 `firmware/*.c/*.h`、`server/`、`web/`、`cloud/`（`cloud/aliyun_env.json` 未读取）。WSL 中所有构建实验均在 `/root/ohos/`（本次）与 `/home/snow/oh_build/`（先前会话）的源码副本内进行。

---

## 1. 结论（Verdict，按实测更新）

**`OHOS_Image.bin` / `OHOS_Image.hex` 能否基于当前仓库 + 源码包构建产出？**

- **YES — 已成功构建并链接出含冷链固件的真实 STM32F407ZGT6 镜像**（`2026-12-28 10:09`）！
  - 产物已复制到 `tools/toolchain/out/`（已被 `.gitignore` 忽略，因内嵌真实 `deviceSecret`，**严禁提交或外传**）：
    - `OHOS_Image`（ELF）：`1,052,504 B`
    - `OHOS_Image.bin`：`438,608 B`（428.33 KiB，占 1 MB Flash 的 **41.8%**）
    - `OHOS_Image.hex`：`1,233,613 B`（起始 `0x08000000`，含 EOF `:00000001FF`）
    - `OHOS_Image.map`：`1,629,790 B`
  - **关键发现**：`base/startup/init`（`begetctl` / `loopevent` / `watchdog_service`，共 16 个 Linux 专有目标）**不在** `OHOS_Image` / `build_kernel_image` 依赖图中；修复 `uart.h`、`hc-gen/Makefile`、`pthread.h.shim`、`littlefs.h` 后，`ninja OHOS_Image build_kernel_image` **758/758 步零错误通过**。
- **BSP 与源码完整性：YES（无需向厂商要板级包）**。`资料/3. 系统源码/openharmony-v4.0-release.tar.gz`（374,870,074 字节，128,497 条目）**完整包含**新大陆 `nlef407` 板级包、vendor 配置、HDF、驱动（oled/pahomqtt/litebus/lwip_adapter…）与示例（`A0_e_shell_list`、`B1_hello_world`），以及 `prebuilts/build-tools/linux-x86/bin/{gn,ninja}`。
- **环境判定**：
  - **Windows 原生**：不能跑 `hb build` / `ninja`（无 hb / 无 linux-x86 gn）；可用 `tools/toolchain/arm-none-eabi-gcc/`（xPack **14.2.1**）做目标文件级检查与 ST-LINK 烧录。
  - **WSL2 Ubuntu 26.04（历史记录，已停用作编译环境）**：旧构建数据见 §6.4。
  - **远程 korea（2 核 / 1.6 GB，可用 614 MB）**：不适合整机编译（易 OOM 且影响线上服务）；仅用于 AMQP 与轻量测试。
  - **远程 opi（RK3588S aarch64，8 核）**：已替换厂商包的 x86_64 构建工具，使用文首的香橙派入口。
- **`firmware/` 3 类审计问题已由 `fw-fix` 修复**（`#23`，严格 `-Wall -Wextra -Werror -DHDF_STUB_STRICT_FORMAT` 下 6 文件全部 0 错 0 警），并已合入 WSL2 `/root/ohos/.../example/C8_coldchain/` 参与整机链接（见 §6.4）。

---

## 2. 源码包内容核查

对象：`E:\Aiproject\鸿蒙单片机\资料\3. 系统源码\openharmony-v4.0-release.tar.gz`

- 大小 **374,870,074 字节（357.50 MB）**，条目 **128,497**；WSL 中实测解压 **1.4 GB / 约 11 秒**。
- 顶层：`test/`、`base/`、`foundation/`、`third_party/`、`drivers/`、`kernel/`、`device/`、`vendor/`、`build/`、`developtools/`、`productdefine/`、`commonlibrary/`、`applications/`、`prebuilts/`，根文件 `build.py` `build.sh` `.gn` `ohos_config.json`。

### 2.1 厂商板级与样例特征（全部命中）

| 关键词 | 命中 | 位置 |
|---|---|---|
| `newland` | 464 条目 | `device/board/newland/`（445）、`vendor/newland/`（17） |
| `nlef407` | 命中 | `device/board/newland/nlef407/{BUILD.gn,example/,liteos_m/,Kconfig.liteos_m.board}`、`vendor/newland/nlef407/config.json` |
| `e_shell_list` | 命中 | `device/board/newland/nlef407/example/A0_e_shell_list/{e_shell_list.c,e_shell_list.h,BUILD.gn}` |
| `mqtt_api.h` | 命中 | `.../liteos_m/drivers/pahomqtt/mqtt_api.h`（`MQTT_PUB_TOPIC_SIZE/SUB/WILL = 64`） |
| `oled.h` | 命中 | `.../liteos_m/drivers/oled/include/oled.h` |
| 板级驱动 | 322 条目 | `liteos_m/drivers/{oled,pahomqtt,nfc,sht3x,lis2dh12,lwip_adapter,litebus,audio,wifi,sensor,fs,mbedtls,shell_adapter,hilog,baidu_api,watch_dog,ftpd,webclient}` |
| 示例 | 9 条目（仅 `A0_e_shell_list/`、`B1_hello_world/`） | `.../example/` |
| `coldchain`/`noh-mi`/`C8_` | 0 命中（预期） | 冷链工程在当前仓库 `firmware/`，尚未合入源码树 |

### 2.2 关键配置与版本混编事实

- 包内 `ohos_config.json` 硬编码 `"root_path": "/home/newlab/packet/openharmony-v4.0-release"`，解压后需 `hb set` 重写。
- `vendor/newland/nlef407/config.json`：`product_name: nlef407`、`device_company: newland`、`board: nlef407`、`type: mini`、`kernel_type: liteos_m`、`kernel_version: 3.1.0`，**`ohos_version: "OpenHarmony 3.2"`**（与 tar 名 `v4.0-release` 不一致）；`init_lite` 开启 `enable_ohos_startup_init_feature_begetctl_liteos = true`。
- `device/board/newland/nlef407/liteos_m/config.gni`：`board_cpu=cortex-m4`、`board_toolchain=arm-none-eabi-gcc`、`board_toolchain_path=""`（走 PATH）、编译选项 `-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard`、`--specs=nano.specs`。
- 源码树同时带两套 hb：`build/hb/`（4.0 新版，入口 `build/hb/main.py`，依赖 `prompt_toolkit==1.0.14 kconfiglib PyYAML requests`）与 `build/lite/hb_internal/`（旧版，对应 pip `ohos-build 0.4.6`）；`prebuilts/build-tools/linux-x86/bin/` 的 `gn 2021 (1cdd270b)` / `ninja 1.11.0` 均为 x86_64 ELF。
- 已知源码瑕疵：`wifi_sta_app.h` 第 **19** 行（厂商原包）`int WifiStaDisconnect(voids);` 拼写错误（注：WSL2 `/home/snow/oh_build/` 解压副本于 `2026-12-28 10:03:22` 已改为 `void`，`src.tar.gz` 原包第 19 行仍为 `voids`）；`kernel/liteos_m/kal/libc/newlib/porting/include/sys/_pthreadtypes.h` 有 pthread 类型但源码树**没有 `<pthread.h>`**；`build/hb/util/preloader/parse_lite_subsystems_config.py` 写 `ohos.build` 用 `O_RDWR|O_CREAT` 未带 `O_TRUNC`（重跑残留旧内容）。

### 2.3 厂商资料与"向厂商要什么"

- 厂商：**北京新大陆时代科技有限公司（NLEdu / NLE Co., Ltd.）**。教程未提供任何在线下载链接或 Docker 镜像；环境全部来自离线资料：`01【产品】参考资料\1. 软件\虚拟机\VirtualBox-7.0.8-156879-Win.exe` + `6.Linux 开发环境\Ubuntu20.04.rar`（用户名/密码 `newlab`/`newlab`）。**当前工程 `资料/` 下未找到 `Ubuntu20.04.rar` 与 VirtualBox 安装包**，只有一个 PDF 教程与 `3. 系统源码`。
- 板级包/SDK **不需要**再要；但建议向厂商确认：① 本 tar 是否即其出包源码（md5）；② 其 Ubuntu 20.04 虚拟机内 `arm-none-eabi-gcc` 与 `hb` 的确切版本；③ 教程 p.178 "卸载 pip 版 ohos-build 后重装源码内 hb" 具体对应 `build/hb` 还是 `build/lite` 及是否有配套补丁；④ 是否能提供已集成环境的 `Ubuntu20.04.rar` 或已编译产物。

### 2.4 教程原文依据（`资料/OpenHarmony系统开发实验教程.pdf`，179 页）

| 页 | 原文要点 |
|---|---|
| p.15–16 §2.1 | VirtualBox 7.0.8 安装；复制 `Ubuntu20.04.rar` 到无中文路径解压并导入，登录密码 `newlab` |
| p.19 §2.3.1 | WinSCP 上传 `openharmony-v4.0-release.tar.gz` 到 `/home/newlab/Desktop` |
| p.21 §2.3.3 | `cd Desktop/`；`tar -zxvf openharmony-v4.0-release.tar.gz` |
| p.22 §2.4.1 | `cd ~/Desktop/openharmony-v4.0-release`；`hb set` → **选 `mini` → 选 `nlef407`**；`hb build -f`；产物 `out/nlef407/nlef407/OHOS_Image.bin` 与 `.hex` |
| p.176 附页 | apt 源换 `http://repo.huaweicloud.com`；安装 `build-essential gcc g++ make zlib* libffi-dev e2fsprogs pkg-config flex bison perl bc openssl libssl-dev libelf-dev libc6-dev binutils binutils-dev libdwarf-dev u-boot-tools gcc-arm-linux-gnueabi mtd-utils cpio device-tree-compiler net-tools git vim openssh-server openjdk-11-jre-headless rsync dosfstools mtools samba`；Python 3.7+（否则装 3.8）；`sudo apt-get install python3-setuptools python3-pip -y`；`sudo pip3 install --upgrade pip -i https://pypi.tuna.tsinghua.edu.cn/simple` |
| p.177–178 | `python3 -m pip install --user ohos-build -i https://pypi.tuna.tsinghua.edu.cn/simple`；**"后续上传代码后，在源码根目录下运行：`python3 -m pip uninstall ohos-build`；`python3 -m pip install ohos-build --user`"**；`export PATH=~/.local/bin:$PATH`；`sudo apt install gcc-arm-none-eabi` |

---

## 3. 本地与远程环境矩阵（实测数据）

原始输出：`tools/toolchain/verify/environment_check.txt`。

| 环境 | OS / 架构 | CPU / 内存 / 可用磁盘 | GCC / arm-none-eabi-gcc | Python / hb | 其他 | `hb build -f` 判定 |
|---|---|---|---|---|---|---|
| **Windows 本机** | Windows 11 x86_64 | 20 核 / 15.6 GB / E: 287 GB | 系统 PATH 无；`tools/toolchain/arm-none-eabi-gcc` = **14.2.1** | 无 hb | Docker Desktop 已装但未启动；无 VMware/VirtualBox、无 Visual Studio；`127.0.0.1:7897` 代理可用 | ❌ 不能 |
| **WSL2 Ubuntu 26.04.1**（仅历史数据，禁止运行） | x86_64，WSL 3.0.5.0，内核 6.18.58.1 | 20 核 / 7.7 GB（可用 6.2 GB）/ 945 GB | `/usr/bin/arm-none-eabi-gcc` 14.2.1 + libnewlib；gcc 15.2.0 | 系统 3.14.4；`/root/ohos/hbvenv`（3.14 + ohos-build 0.4.6 + kconfiglib 等）；`/home/snow/oh_build/hbvenv`（3.9.25 + ohos-build 1.0.0） | 源码树自带 gn/ninja（x86_64 可用） | ✅ **已成功产出 `OHOS_Image.bin/.hex`**（`ninja OHOS_Image build_kernel_image`，758/758，§6.4） |
| 远程 **korea**（43.108.12.255，root） | Debian 12，6.1.0-33-amd64 x86_64 | 2 核 / 1676 MB（可用 614 MB）/ swap 2 GB / `/` 20 GB 可用 | gcc 12.2.0；**无 arm-none-eabi-gcc** | 3.11.2；无 hb | 有 make/git/tar/xz/curl/ninja；无 gn；aliyun 301 / github 200 / pypi 200；已占内存约 1.1 GB（magpie/nginx 等） | ❌ 不建议（OOM 风险 + 影响线上服务） |
| 远程 **opi**（MyOpi） | Ubuntu 22.04，RK3588S **aarch64** | 8 核 / 16 GB | arm-none-eabi-gcc 14.2.1 | 3.10.12，源码版 hb | ARM64 GN 2677 和 Ninja 1.10.1 | 固件两项目标已通过，详见文首 |

WSL 状态澄清：`wsl --status` / `wsl -l -v` 正常返回 `Ubuntu (Running, VERSION 2)` 与 `docker-desktop (Stopped)`——**WSL 已安装且可用，此前"WSL 不可用"是误判**（无需管理员/重启）。

---

## 4. 已落地工具链与安全 stubs

### 4.1 工具链

- 实际安装：`tools/toolchain/arm-none-eabi-gcc/` = **xPack GNU Arm Embedded GCC 14.2.1 20241119**（`arm-none-eabi-size` 2.43.1）；zip 在 `tools/toolchain/_dl/xpack-arm-none-eabi-gcc-14.2.1-1.1-win32-x64.zip`（308.4 MB）；目录占用 1382.6 MB。
- 本次通过 `http://127.0.0.1:7897` 代理从 GitHub Release 另下载了 xPack 13.3.1 zip 到 `tools/toolchain/downloads/xpack-arm-none-eabi-gcc-13.3.1-1.1-win32-x64.zip`（265.6 MB + `.sha`，SHA256 校验通过，**未安装、可删**），实测下载 18 s、14.5 MB/s。当前生效版本以 `arm-none-eabi-gcc --version` 为准（14.2.1）。
- 验证：`arm-none-eabi-gcc.exe (xPack GNU Arm Embedded GCC x86_64) 14.2.1 20241119`。

### 4.2 厂商头文件 stubs（`firmware/stubs/`，本次新建/核对）

`platform_if.h`、`gpio_if.h`、`pwm_if.h`、`i2c_if.h`、`hdf_log.h`、`cmsis_os2.h`、`oled.h`、`e_shell_list.h`、`mqtt_api.h`。  
结构与宏均对照 tar 内真实头文件核对（`struct PwmConfig`、`struct I2cMsg`、`PWM_ENABLE_STATUS`、`struct E_SHELL_T` 字段、`MQTT_CONNE_T` 的 `clinetId` 拼写、`MQTT_PUB/SUB/WILL_TOPIC_SIZE=64`、`enum QoS` 等）。`hdf_log.h` 默认不启用 printf format 属性（与真实 liteos_m `hdf_log_adapter.h` 的 `hal_trace_printf` 一致），加 `-DHDF_STUB_STRICT_FORMAT` 可开启严格格式审计。

---

## 5. 真实 ARM 交叉编译器验证固件

复现脚本：`tools/toolchain/verify/run_syntax_check.ps1`；日志：`tools/toolchain/verify/SYNTAX_CHECK.log`。

### 5.1 任务指定命令（全部通过）

```
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard -std=c99 \
  -Wall -Wextra -Werror -DSTM32F407xx -D__LITEOS_M__ -fsyntax-only \
  -Ifirmware/stubs -Ifirmware/include -Ifirmware/algo -Ifirmware <file>
```

```
>>> firmware/algo/algo_core.c  exit=0
>>> firmware/algo/aliyun_auth.c  exit=0
>>> firmware/sensor_drv.c  exit=0
>>> firmware/app_monitor.c  exit=0
>>> firmware/iot_mqtt.c  exit=0
>>> firmware/app_main.c  exit=0
>>> host_test/test_algo.c  exit=0
PASS1_FAIL_COUNT=0
```

### 5.2 严格审计暴露的固件真实问题（未改固件源码）

1. **严格格式审计**（`-DHDF_STUB_STRICT_FORMAT -Wall -Wextra -fsyntax-only`）：仅 `sensor_drv.c:384` 一条：
   `warning: format '%d' expects argument of type 'int', but argument 3 has type 'int32_t' {aka 'long int'} [-Wformat=]`（`HDF_LOGE("%s PwmSetDuty failed ret=%d", LOG_TAG, ret)`）。真实构建中 `hal_trace_printf` 无 format 属性不会报，但建议改 `%ld` 或 `(int)ret`。
2. **`-Og -c -Wall -Wextra`（无 -Werror）**：6 文件全部 exit=0；但：
   - `iot_mqtt.c` 4 处 `[-Wformat-truncation=]`（行 269/314/331/397：`snprintf` 将最大 127~191 字节的 `%s` 写入 64 字节缓冲区）
   - `app_main.c:50` `ColdChainDebugCmd`、`:58` `ColdChainNetCmd`：`[-Wunused-function]` —— 两个 static 函数**从未被引用**，即 `firmware/README.md` 提到的串口命令 `e coldchain_debug` / `e coldchain_net` **实际未注册**（`ColdChainReg()` 只注册了 `coldchain`）。
3. 带 `-Werror` 的 `-Og -c`：`iot_mqtt.c`、`app_main.c` 失败（`-Werror=format-truncation`、`-Werror=unused-function`）；其余 4 个文件 exit=0。

> 说明：`-fsyntax-only` 不触发中端 warning（`-Wformat-truncation`/`-Wunused-function`），所以任务指定命令是 0 错误；上表是更严格 `-c` 编译才暴露的真实问题。

### 5.3 目标文件与主机自检

`tools/toolchain/verify/*.o`（Cortex-M4 hard-float，`-Og -ffunction-sections -fdata-sections`）：

| 文件 | 字节 | text | data | bss |
|---|---:|---:|---:|---:|
| algo_core.o | 3348 | 756 | 0 | 0 |
| aliyun_auth.o | 5308 | 1968 | 0 | 0 |
| sensor_drv.o | 9448 | 1994 | 0 | 24 |
| app_monitor.o | 15012 | 3875 | 0 | 500 |
| iot_mqtt.o | 10988 | 2907 | 0 | 1144 |
| app_main.o | 2988 | 639 | 4 | 0 |

- 主机自检（korea，gcc 12.2.0）：`test_algo.c + algo_core.c + aliyun_auth.c -lm` 编译并运行 → **`PASS=88 FAIL=0`**（文件在 `/root/coldchain_build/fw/host_test/`，仅读/写自有目录，未触碰 korea 服务）。
- 未做整机 ELF 链接（缺厂商启动文件/链接脚本/内核库，不在本仓库范围）。

---

## 6. WSL 中真实 `hb build` 尝试记录（本次核心进展）

WSL 中存在两套源码副本：

| 位置 | Python / hb | 进度 |
|---|---|---|
| `/root/ohos/openharmony-v4.0-release` + `/root/ohos/hbvenv`（本次） | Python 3.14.4；源码版 hb（`build/hb/main.py`） | preloader + GN 成功；ninja 795 步通过 600+，**剩 19 个失败** |
| `/home/snow/oh_build/openharmony-v4.0-release` + `hbvenv`（先前） | Python 3.9.25 + `ohos-build 1.0.0`（源码 `build/hb` 安装） | 已到 ninja，最新 `build4.log` 停在 **3 个 `wifi_sta_app.h` `voids` 笔误**失败（`wifi_ap_app.o`/`wifi_sta_app.o`/`wifi_sta_cmd.o`）；`wifi_sta_app.h` L19 现已改为 `void`（`10:03:22`）；`example/` 下仅 `A0_e_shell_list`、`B1_hello_world`、`BUILD.gn`，**尚未**合入/软链 `coldchain_monitor` / `C8_coldchain` / `device_triples.h` |

### 6.1 本次在 WSL 完成的步骤

1. apt 源换华为云（`ubuntu.sources.bak` 已备份）；`apt install --no-install-recommends build-essential gcc-arm-none-eabi python3-pip python3-venv zlib1g-dev libffi-dev pkg-config`，再补 `libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib`（首次漏装导致 `fatal error: string.h: No such file or directory`）。
2. WSL 解压 tar：`tar -xzf ... -C /root/ohos`，**1.4 GB / 11 s**。
3. Python 3.14 兼容与 hb 选择：
   - pip 版 `ohos-build 0.4.6`（`build/lite/hb_internal`）**不能用于 4.0 源码**：`hb build -f` 报 `Unable to load out/nlef407/nlef407/build_configs/BUILD.gn`；
   - 改用源码自带 4.0 `python3 build/hb/main.py build -f --product nlef407@newland`（`hb set` 因 prompt_toolkit 1.0.14 在 Py3.14 下 `from collections import Mapping` 失败，但 `build -p` 自动完成产品设置）；
   - 安装 `setuptools`、`"prompt_toolkit==1.0.14" kconfiglib PyYAML requests`；写 `pipes.py` shim（Py3.14 移除了 `pipes`）；PATH 加 `/root/ohos/hbvenv/bin`（提供 `genconfig`）。
4. 修复的源码/构建问题（补丁已导出到 `tools/toolchain/patches/`，均在 WSL 副本中，未动仓库）：

| 补丁文件 | 内容 | 解决的问题 |
|---|---|---|
| `03_lite_config_gcc14_compat_cflags.patch` | `build/lite/config/BUILD.gn` 的 `common` config 追加 `-Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration -Wno-implicit-int -Wno-return-mismatch` 和 `-DPTHREAD_MUTEX_INITIALIZER=_PTHREAD_MUTEX_INITIALIZER` | GCC 14 把旧警告升为错误（`init_log.c:145 SetInitCommLog` 指针类型不兼容）；mbedtls `threading.c:118 PTHREAD_MUTEX_INITIALIZER undeclared` |
| `01_lb_adapter_include_pthread.patch` + `pthread.h.shim` | `litebus/adapter/liteos_m/lb_adapter.h` 加 `#include <pthread.h>`；同目录新增 `pthread.h`（`#include <sys/types.h>` + `<sys/_pthreadtypes.h>` + 7 个函数原型） | litebus 多个 `.c` 报 `unknown type name 'pthread_mutex_t'`（源码树无 `<pthread.h>`） |
| `02_wifi_sta_app_typo_voids.patch` | `lwip_adapter/include/wifi_sta/wifi_sta_app.h:19`：`voids` → `void` | GCC 14 下 `-Wdeclaration-missing-parameter-type` 成错误；也是 `/home/snow` 路径 build4 的停点 |
| `pipes.py.shim` | venv 的 `pipes.py`（`quote = shlex.quote`） | Py3.14 移除 `pipes`，`build/scripts/util/build_utils.py:15` 报 `ModuleNotFoundError` |
| 清理 `out/` | `rm -rf out` 重跑 | `parse_lite_subsystems_config.py` 未用 `O_TRUNC`，`out/preloader/.../ohos.build` 重跑残留 `}on"}` 导致 JSON `Extra data` |

### 6.2 剩余 19 个失败（`ninja -k 0` 全量收集，详见 `tools/toolchain/patches/wsl_remaining_errors.txt`）

1. **`beget_ext.h:22: fatal error: hilog_lite/hiview_log.h: No such file or directory`**（12 处，`base/startup/init` 的 loopevent/log/begetctl 等）：头文件真实存在于 `base/hiviewdfx/hilog_lite/interfaces/native/kits/hilog_lite/hiview_log.h`，是这些模块的 GN include 路径未包含 `.../kits`（父目录）或写成了子目录，需要补 include_dirs。
2. **Linux 专有头**：`base/startup/init/services/loopevent/signal/le_signal.h` 引 `sys/signalfd.h`、`loop/le_epoll.h` 引 `sys/epoll.h`、`init_watchdog.c` 引 `linux/types.h`、`begetctl.param_cmd.c` 经 newlib `termios.h` 引 `sys/termios.h`——standard/Linux 的 init 代码被 `init_lite` 的 begetctl 特性带进 mini 构建，与 4.0 框架的 mini 适配问题。
3. **`hc-gen` 主机工具（C++，src/option.h/token.h/ast.h）**：`uint32_t/uint64_t has not been declared`——Ubuntu 26.04 的 GCC 15 头文件收紧（缺 `<cstdint>`），加 `-include cstdint` 或换 GCC 12/13 可绕过（它是 host 工具，不影响 ARM 交叉编译选项）。
4. **`kernel/liteos_m/kal/posix/src/pthread.c`**：缺 musl `pthread.h` 中的 `PTHREAD_CANCEL_ENABLE/DEFERRED/ASYNCHRONOUS/DISABLED/CANCELED` 宏及 `pthread_exit` 原型；`uart.h:8` 缺 `#include <stdint.h>`（`S00_Init_service`）。

### 6.3 判断与耗时预估

- 已通过跳过非固件目标 `begetctl` / `loopevent` / `watchdog_service`（直接构建 `OHOS_Image` + `build_kernel_image`）并补齐 4 个最小补丁完成全量链接，**无需**等待厂商 `Ubuntu20.04.rar`。

### 6.4 最终整机链接与冷链固件集成验证（`2026-12-28 10:09`）

在 `/root/ohos/openharmony-v4.0-release` 中追加以下补丁（已全部导出至 `tools/toolchain/patches/`）：

| 补丁文件 | 目标文件 | 修复内容 |
|---|---|---|
| `04_shell_uart_stdint.patch` | `device/board/newland/nlef407/liteos_m/drivers/shell_adapter/include/uart.h` | 补 `#include <stdint.h>`（修复 `unknown type name 'uint8_t'`） |
| `05_hc_gen_cstdint.patch` | `drivers/hdf_core/framework/tools/hc-gen/Makefile` | `CXX_FLAGS` 追加 `-include cstdint`（修复 GCC 15 主机编译报错） |
| `pthread.h.shim`（更新） | `device/board/newland/nlef407/liteos_m/drivers/litebus/adapter/liteos_m/pthread.h` | 补齐 LiteOS-M musl 的 `PTHREAD_CREATE_*`、`PTHREAD_CANCEL_*`、`PTHREAD_CANCELED` 常量及 `pthread_exit`/`pthread_setcancelstate`/`pthread_setcanceltype` 原型 |
| `06_littlefs_los_compiler.patch` | `device/board/newland/nlef407/liteos_m/drivers/fs/littlefs/include/littlefs.h` | 补 `#include "los_compiler.h"`（修复 `unknown type name 'UINT32'`） |
| `07_example_register_coldchain.patch` | `device/board/newland/nlef407/example/BUILD.gn` | 在 `"A0_e_shell_list"` 之后注册 `"C8_coldchain"`（保证 `isAutoRun=1` 生效） |

**合入内容**（排除 `stubs/` 与 `host_test/`）：将 `fw-fix` 修复后的 `firmware/{BUILD.gn,app_main.c,app_monitor.*,sensor_drv.*,iot_mqtt.*,device_triples.h,include/*,algo/*}` 复制到 `device/board/newland/nlef407/example/C8_coldchain/`。

**构建命令**：
```bash
cd /root/ohos/openharmony-v4.0-release/out/nlef407/nlef407
export PATH="/root/ohos/hbvenv/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
/root/ohos/openharmony-v4.0-release/prebuilts/build-tools/linux-x86/bin/ninja -k 0 OHOS_Image
/root/ohos/openharmony-v4.0-release/prebuilts/build-tools/linux-x86/bin/ninja build_kernel_image
```

- **基线构建**（未含 `C8_coldchain`）：`OHOS_Image` 链接成功（`914,228 B`）。
- **含冷链固件构建**：**`758/758` 步全部通过**，`NINJA_COLDCHAIN_RC=0`，`build_kernel_image` 成功产出 `.bin` / `.hex` / `.map`。

**最终镜像指标与校验（v6，`#114` 集成 `WM8978` + `I2S2` 6 条中文语音播报后重编，已复制到 `tools/toolchain/out/`，gitignored）**：

| 文件 | 大小 (B) | SHA-256 |
|---|---:|---|
| `OHOS_Image`（ELF） | 1,188,820 | `c10a313901891b6d7c4be1ba210cf0dd9a159488efe663f1b77af47e31ea9ccd` |
| `OHOS_Image.bin` | 538,616 | `87ec19e71a947bf767c33e01b7a267de7568fb0bdbcd341c29ab73f251d195d1` |
| `OHOS_Image.hex` | 1,514,926 | `b614be4e549c5cd7189bf35cdd046f82c7958d43d498e692d28ca319bd20543e` |
| `OHOS_Image.map` | 1,639,488 | — |

- `arm-none-eabi-size OHOS_Image`：`text=535,240`、`data=3,320`、`bss=111,124`、`dec=649,684`（`0x9e9d4`；Flash 占 `1 MB` 的 **51.4%**，余约 `498 KiB`）。
- Intel HEX 首尾校验：首行 `:020000040800F2`（Flash 基址 `0x08000000`），入口 `:040000050803F00DEF`，尾行 `:00000001FF`。
- 新增音频链接符号：`WM8978_Init` (`0x0803a8fc`)、`AudioInit` (`0x0803acb0`)、`AudioPlayerOpen` (`0x0803ad54`)、`MX_I2S2_Init` (`0x0803afe8`)、`ColdChainVoiceCmd` (`0x080469f4`)、`voice_drv_init` (`0x08049cac`)、`voice_drv_deinit` (`0x08049d84`)、`voice_drv_play` (`0x08049dbc`)。
- 未定义符号：`arm-none-eabi-nm -u OHOS_Image` → **0 条**。
- 真实凭据/Wi-Fi 核验（未打印任何密钥/密码）：不含占位串 `"using placeholder example triples"` 与 `"YOUR_WIFI_SSID"`；含 `OPI`（`strings -n 3`）。
- **关键符号核验（`arm-none-eabi-nm OHOS_Image`）**：
  - `__zinitcall_app_feature_EShellCmdReg` = `0x080559bc`
  - `__zinitcall_app_feature_ColdChainReg` = `0x080559c0`（紧跟 `EShellCmdReg` 之后；`ColdChainReg()` 先注册 `coldchain_debug` / `coldchain_net`，最后注册 `coldchain` 以触发 `e_shell_list.c:32-34` 上电自启）
  - `ColdChainReg` (`0x08045c8c`)、`ColdChainExit` (`0x08045d78`)、`ColdChainNetCmd` (`0x08045d94`)、`ColdChainDebugCmd` (`0x08045e18`)、`ColdChainEntry` (`0x08045e60`)
  - 业务符号全量链接：`app_monitor_*`、`iot_mqtt_*`、`sensor_drv_*`、`algo_*`、`aliyun_build_mqtt_auth`、`MqttApi*`、`WifiStaConnect`、`OledInit`。
- **真实树编译 2 类无害警告（供参考，不阻断）**：
  - `app_main.c:80`：`unsigned conversion from 'int' to 'uint16_t' changes '65536' to '0' [-Woverflow]`（预期行为：`e_shell_list.c` L87–91 在 `stackSize == 0` 时回退默认 64KB 堆栈）。
  - `sensor_drv.c:24` / `app_monitor.c:35` / `iot_mqtt.c:28`：`"LOG_TAG" redefined`（厂商公共头已定义 `LOG_TAG`）。

> [!WARNING]
> `tools/toolchain/out/OHOS_Image*` 内嵌了真实 `deviceSecret`，已加入 `.gitignore`，**切勿提交 Git 或外传**。

---

## 7. 下一步命令清单

### 7.1 Windows 本机（已验证可用）

```powershell
cd 'E:\Aiproject\鸿蒙单片机'
# 复现本次语法检查 + 严格审计 + 目标文件：
pwsh -NoProfile -ExecutionPolicy Bypass -File tools\toolchain\verify\run_syntax_check.ps1
# 结果：tools\toolchain\verify\SYNTAX_CHECK.log
# 或使用已有 check_firmware.ps1（不含 -Og 严格审计）：
pwsh -File tools\toolchain\check_firmware.ps1
```

### 7.2 WSL 继续 `hb build`（本次路线，Python 3.14 + 源码 hb）

```powershell
wsl -d Ubuntu -u root
```

```bash
cd /root/ohos/openharmony-v4.0-release
export PATH=/root/ohos/hbvenv/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
/root/ohos/hbvenv/bin/python3 build/hb/main.py build -f --product nlef407@newland
# 只跑 ninja 查看剩余错误：
cd out/nlef407/nlef407 && /root/ohos/openharmony-v4.0-release/prebuilts/build-tools/linux-x86/bin/ninja -k 0
# 产物：
ls -la out/nlef407/nlef407/OHOS_Image.bin out/nlef407/nlef407/OHOS_Image.hex
```

### 7.3 WSL 另一套目录（先前会话，Python 3.9 + 已装 ohos-build 1.0.0，已过 voids 补丁需再做）

```bash
cd /home/snow/oh_build/openharmony-v4.0-release
export PATH=/home/snow/oh_build/hbvenv/bin:$PATH
# 先应用 tools/toolchain/patches 中补丁（注意路径是 /home/snow/oh_build/openharmony-v4.0-release）
hb build -f
```

### 7.4 远程主机（只用于验证，不建议整机构建）

```powershell
ssh korea 'cd /root/coldchain_build/fw/host_test && gcc -std=c99 -Wall -Wextra -O0 -I../algo test_algo.c ../algo/algo_core.c ../algo/aliyun_auth.c -lm -o test_algo && ./test_algo'
# 可选清理： ssh korea 'rm -rf /root/coldchain_build'
```

### 7.5 全新 Ubuntu 22.04/24.04 环境从零开始（参考）

```bash
sudo apt-get update
sudo apt-get install -y build-essential gcc-arm-none-eabi libnewlib-arm-none-eabi \
  libstdc++-arm-none-eabi-newlib python3-pip python3-venv
python3 -m venv ~/hbvenv && ~/hbvenv/bin/pip install "prompt_toolkit==1.0.14" kconfiglib PyYAML requests
# 将 tools/toolchain/patches/*.patch 应用到源码根（GCC>=14 时必须；并把 pthread.h.shim 放到 litebus/adapter/liteos_m/pthread.h）
export PATH=$HOME/hbvenv/bin:$PATH
python3 build/hb/main.py build -f --product nlef407@newland
ls -la out/nlef407/nlef407/OHOS_Image.{bin,hex}
```

---

## 8. 文档与实际状态差异（更新）

| # | 项目 | 先前表述 | 最新实测 |
|---|---|---|---|
| 1 | WSL 是否可用 | "wsl -l -v 报错，WSL 不可用" | **错误**：WSL Ubuntu 26.04 已安装且正常运行，可直接用于构建实验 |
| 2 | WSL `hb build` 距离成功 | "只差把 venv/bin 加入 PATH" | 加 PATH 后仍失败于 GCC14/15 与 3.2/3.1.0 配置混编，已补丁推进到 795 步中剩 19 个失败（§6） |
| 3 | pip 版 `ohos-build` | 教程建议 `pip install ohos-build --user` 后重装源码 hb | 实测 pip 版 0.4.6（lite hb）不能编 4.0 源码（缺 build_configs）；4.0 应使用源码 `build/hb/main.py`（或 `pip install ./build/hb` 得到 1.0.0，如 `/home/snow` 路径） |
| 4 | 工具链版本 | 13.3.1（旧文档） | 当前 `tools/toolchain/arm-none-eabi-gcc` 实际为 **14.2.1**（`downloads/` 中 13.3.1 zip 未安装，可删） |
| 5 | `firmware/README.md` 串口命令 | 声称 `e coldchain_debug` / `e coldchain_net` 可用 | 源码中 `ColdChainDebugCmd` / `ColdChainNetCmd` 未被注册（`-Wunused-function`），实际不可用，需修 `app_main.c`（不在本次可写范围） |
| 6 | 源码包版本 | `openharmony-v4.0-release` | vendor `config.json` 仍写 `OpenHarmony 3.2` / `kernel_version 3.1.0`，属混编来源 |

---

## 附：本次新增/更新文件清单

- `tools/toolchain/arm-none-eabi-gcc/`（xPack 14.2.1，1382.6 MB）
- `tools/toolchain/downloads/xpack-arm-none-eabi-gcc-13.3.1-1.1-win32-x64.zip`（265.6 MB，未安装，可删）+ `.sha`
- `tools/toolchain/verify/`：`SYNTAX_CHECK.log`、`environment_check.txt`、`run_syntax_check.ps1`、6 个 `.o`
- `tools/toolchain/patches/`：`01_lb_adapter_include_pthread.patch`、`02_wifi_sta_app_typo_voids.patch`、`03_lite_config_gcc14_compat_cflags.patch`、`pthread.h.shim`、`pipes.py.shim`、`wsl_remaining_errors.txt`
- `firmware/stubs/`：`platform_if.h`、`gpio_if.h`、`pwm_if.h`、`i2c_if.h`、`hdf_log.h`、`cmsis_os2.h`、`oled.h`、`e_shell_list.h`、`mqtt_api.h`
- `docs/TOOLCHAIN_SETUP.md`（本文，合并上一版只读评估与本轮实测）
- WSL 内部：`/root/ohos/`（源码副本 1.4 GB + venv + out，~2 GB）、`/home/snow/oh_build/`（先前路径，未改动）
- korea 内部：`/root/coldchain_build/fw/`（algo 与 host_test 副本，~几十 KB）
---

# 附录 A：2026-12-28 10:05 实测打通记录（`hb build -f` → build success）

> 上文 §1~§6 写于 10:04 之前，其中"尚未产出 OHOS_Image.bin / WSL 有 19 个失败目标"是当时状态。**10:05 已在 WSL 的 `/home/snow/oh_build/openharmony-v4.0-release` 上实测 `hb build -f` 输出 `build success`**，产出可烧录的 `OHOS_Image.bin/.hex`。本附录为准。

## A.1 结果

- 命令：`PATH=/home/snow/oh_build/hbvenv/bin:$PATH && cd /home/snow/oh_build/openharmony-v4.0-release && hb build -f`（hb 1.0.0，Python 3.9.25 venv，`/usr/bin/arm-none-eabi-gcc` 14.2.1，20 核每次全量约 3 s 增量/首次约 2 分钟）
- 日志：`tools/toolchain/logs/wsl_hb_build_success.log`（`[OHOS INFO] build success / Cost time: 0:00:03`）
- 产物（WSL `out/nlef407/nlef407/`，已拷贝到 `tools/toolchain/build_output/nlef407_baseline/`）：

| 文件 | 大小 | 说明 |
|---|---|---|
| `OHOS_Image.bin` | 394,004 B | `file`：ARM Cortex-M firmware, initial SP 0x20020000, reset 0x08039384；sha256 `9957824ebcefdcfc5ee3357f9141403b59073eee3deddf8ab7ac9503ca0745a9` |
| `OHOS_Image.hex` | 1,108,174 B | Intel HEX；sha256 `51b925dff3507c947cc90a128d1de6384b7337460cef2a45b03f3764f3422fa7` |
| `OHOS_Image.map` | 1,581,551 B | 链接 map |
| `OHOS_Image`（ELF） | 914,228 B | 32-bit ARM EABI5 静态链接，含调试信息 |

注意：这是**纯厂商基线镜像**（`example/BUILD.gn` 只含 `A0_e_shell_list`、`B1_hello_world`），**未包含 `firmware/`（coldchain）代码**；把 `firmware/` 放入 `example/C8_coldchain/` 并注册后再 `hb build -f` 即可产出带冷链应用的固件（本子代理未改源码树）。

## A.2 真正的卡点与 6 个补丁（全在 WSL 源码副本内，未改工程 `firmware/`）

0. **`genconfig` 不缺**：装完源码树 `build/hb` 后 `kconfiglib` 把 `genconfig` 装进 `/home/snow/oh_build/hbvenv/bin/`（`head hbvenv/bin/genconfig` 可见 `from genconfig import main`）。把 `hbvenv/bin` 加进 PATH 后 GN 阶段一次通过。另：Python 必须 3.9（3.10+ 时 `prompt_toolkit==1.0.14` 报 `cannot import name 'Mapping' from 'collections'`），`hb set --product-name nlef407` 可非交互执行并重写 `ohos_config.json`。
1. **GCC 14 严格化**：`device/board/newland/nlef407/liteos_m/config.gni` 的 `board_cflags` 追加 `-Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration -Wno-error=return-type -Wno-error=implicit-int`（首先卡在 `base/startup/init/services/log/init_log.c:145 SetInitCommLog(InitLog)`）。
2. **litebus 适配层**：`drivers/litebus/adapter/liteos_m/lb_adapter.h` 用 `pthread_mutex_t` 但未 `#include <pthread.h>`；`drivers/litebus/BUILD.gn` 的 `include_dirs` 缺 kernel 头路径。补 `#include <pthread.h>` 并在 `config("public") include_dirs` 增加 `//kernel/liteos_m/kal/libc/newlib/porting/include`、`//kernel/liteos_m/kal/posix/include`、`//kernel/liteos_m/kernel/include`、`//kernel/liteos_m/utils`、`//kernel/liteos_m/components/cpup`。
3. **厂商笔误**（GCC14 下为 error）：`drivers/lwip_adapter/include/wifi_sta/wifi_sta_app.h:19` `int WifiStaDisconnect(voids);` → `(void)`。
4. **`drivers/shell_adapter/include/uart.h`** 用 `uint8_t` 缺 `#include <stdint.h>`（首行补上）。
5. **`drivers/fs/littlefs/include/littlefs.h`** 用 `UINT32` 缺定义：首行补 `#include "los_compiler.h"`（不要用 `typedef uint32_t UINT32`，arm-none-eabi 上 `uint32_t` 是 `unsigned long` 与 `los_compiler.h` 的 `unsigned int` 冲突）。
6. **hc-gen 宿主机工具（GCC 15 libstdc++）**：`drivers/hdf_core/framework/tools/hc-gen/Makefile` 的 `CXX_FLAGS` 追加 `-include cstdint -include cstdio -include cstring -include cstdlib -include cinttypes`（`token.h/option.h/ast.h` 等缺 `<cstdint>`），并清掉其 `build/` 与 `out/.../obj/drivers/hdf_core/framework/tools/hc-gen`。

一键脚本：`tools/toolchain/wsl_build_nlef407.sh`（幂等，自动打 6 个补丁、执行 `hb build -f`、列出产物 sha256）。

## A.3 其它核查补充

- **本机 WSL 实际可用**：`wsl --status` 退出码 0；`wsl -l -v` → `Ubuntu Running v2`、`docker-desktop Stopped`；Ubuntu 26.04.1 LTS，20 核，MemTotal 7.9 GB / 可用 6.4 GB，Swap 2 GB，根分区 951 GB 可用。此前"wsl 不可用"为 GBK 乱码误判。
- 本机 Docker Desktop 已装未启动（无进程、`docker version` 无 Server）；无 VirtualBox/VMware/Visual Studio；资料中无厂家 `Ubuntu20.04.rar` 镜像。
- **远程主机**（直接 `ssh.exe` 探测，只读）：
  - korea：Debian 12 x86_64，2 核，1.6 GiB（可用 569 MiB），`/` 仅剩 20 GB，gcc 12.2 / python 3.11 / 无 arm-none-eabi-gcc / 无 hb；github 200、aliyun 301、huaweicloud 301、pypi 200；运行 magpie/xray/nginx/bun/mihomo 等 → **不适合**整机编译。
  - opi 初次检查时缺少 ARM64 工具。12 月 29 日通过连接池经 `opi-korea` 接入，安装用户目录工具链并完成实测，见文首。
- **工具链落地**：xPack GNU Arm Embedded GCC 14.2.1（win32-x64）→ `tools/toolchain/arm-none-eabi-gcc/`（1382.6 MB）；zip 存 `tools/toolchain/_dl/xpack-arm-none-eabi-gcc-14.2.1-1.1-win32-x64.zip`（323,368,593 B，sha256 `0b2d496b383ba578182eb57b3f7d35ff510e36eda56257883b902fa07c3bba55`，走 127.0.0.1:7897 代理 17 s）。`tools/toolchain/check_firmware.ps1` 一键语法检查（6/6 PASS，日志 `logs/syntax_check.log`）；主机侧 `host_test` 用 WSL gcc 15 编译运行 `PASS=88 FAIL=0`。
- **WSL 内已保留**：`/home/snow/oh_build/openharmony-v4.0-release`（1.4 GB，已打补丁）、`src.tar.gz`（357 MB）、`hbvenv`（25 MB）。Windows 侧新增 `tools/toolchain/logs/`、`tools/toolchain/build_output/nlef407_baseline/`、`wsl_setup_hb.sh`、`wsl_build_nlef407.sh`、`check_firmware.ps1`。
