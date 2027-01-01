# 冷链监测仪固件代码图谱

[完整 JSON](firmware.json) · [GraphML](firmware.graphml) · [放大查看关键路径](overview.svg) · [生成工具](../../tools/codegraph/generate.py) · [验证记录](verification.txt)

![从系统启动到采样、网络订阅、云端调参与语音播报的五条源码路径](overview.svg)

## 怎样读图

以采样为例，[监测任务](../../firmware/app_monitor.c#L636)调用 `monitor_sample`，后者在[第 311 行](../../firmware/app_monitor.c#L311)读取温湿度。[驱动](../../firmware/sensor_drv.c#L168)通过 `i2c_read` 调用 [I2cTransfer](../../firmware/sensor_drv.c#L63)。图中接口节点指向 [HDF 头文件桩的声明](../../firmware/stubs/i2c_if.h#L34)。板上 I2C1、SHT31、LIS2DH12 和 NFC 接线见[硬件约束](../HARDWARE_CONSTRAINTS.md)。

云端下行走另一条路径。[订阅处](../../firmware/iot_mqtt.c#L353)把 `property_set_callback` 赋给 `sub.cb`。收到消息后，回调调用 `handle_property_set`，解析后可进入 [app_monitor_set_temp_max](../../firmware/iot_mqtt.c#L213)。因此从启动函数追踪下行控制时，要同时保留 `calls`、`registers` 和 `starts_thread`。

## 覆盖范围

目标为 STM32F407ZGT6 上的 OpenHarmony LiteOS-M 应用。正式固件通过 [BUILD.gn](../../firmware/BUILD.gn) 的 `kernel_module` 接入 `nlef407`，整机使用 `hb`、GN、Ninja 与 ARM GCC。图谱只解析项目的 `firmware/`。厂商资料、系统实现、云端、Web 和服务器不在本图内。

| 范围 | 当前数据 |
| --- | --- |
| 分析输入 | 1 份 BUILD.gn、8 份 C 文件、19 份头文件。其中生产 C 文件 7 份，共 2,751 行 |
| 文件分组 | 生产、普通头文件、主机测试、接口桩、配置、生成资源、构建清单 |
| 图谱 | 433 个节点，1,601 条有向关系，含 37 个具名类型节点和 68 个配置宏 |
| 函数及调用点 | 生产 106 个函数、420 个直接调用点。主机测试 9 个函数、60 个直接调用点 |
| 异步关系 | 8 处入口或回调注册、2 处线程启动 |
| 外部接口 | 51 个接口声明。覆盖 I2C、GPIO、PWM、OLED、WM8978/I2S、CMSIS-RTOS2、e_shell、Wi-Fi 和 MQTT。是否调用以入边为准 |

物理行数包含末尾无换行符的行。生成的 `voice_prompts.h` 保留类型和宏，跳过音频数组初始化内容。图中只记录配置名和引用位置。私密头文件 `device_triples.h` 仅保留可选依赖占位，解析时使用 `device_triples.example.h`。

## 查询

在仓库根目录通过 fastsh 内置 jq 读取 JSON。下面的四条查询依次统计生产函数、反查 I2C 调用点、列出注册和线程入口、追踪 MQTT 栈大小的别名。

```sh
jq '[.nodes[] | select(.kind == "function" and .role == "production")] | length' docs/codegraph/firmware.json

jq -c '.edges[] | select(.kind == "calls" and .target == "fn:I2cTransfer") | [.source,.path,.line]' docs/codegraph/firmware.json

jq -c '.edges[] | select(.kind == "registers" or .kind == "starts_thread") | [.kind,.source,.target,.line]' docs/codegraph/firmware.json

jq -c '.edges[] | select(.target == "macro:firmware/include/app_config.h:APP_MQTT_PUB_TASK_STACK") | [.kind,.source,.line]' docs/codegraph/firmware.json
```

当前 I2C 查询返回 `firmware/sensor_drv.c` 第 49、63、83 行。MQTT 栈大小在配置头第 25 行定义，由 `iot_mqtt.c` 第 55 行的 `MQTT_TASK_STACK` 引用。

## 数据格式与导入

`firmware.json` 顶层含 `schema`、`profile`、`nodes`、`edges`。通过 `nodes[].id` 连接 `edges[].source` 和 `edges[].target`。路径相对仓库根目录，行号和列号从 1 开始。文件内静态函数的 ID 包含路径。结构体标签和同名 typedef 分属不同类型节点。相同源、目标之间可以有多条边，每条边保留对应源码位置。

| 关系 | 方向 |
| --- | --- |
| `contains`、`builds` | 目录到子项、GN 清单到生产 C 文件 |
| `includes`、`optional_include` | 文件到当前启用的头文件、文件到被隔离的设备配置头 |
| `defines`、`declares` | 文件到定义或声明 |
| `calls`、`registers`、`starts_thread` | 调用者到被调函数、注册者到入口或回调、线程创建者到任务 |
| `uses_type`、`uses_config`、`uses_macro` | 使用方到类型、配置或普通宏 |
| `aliases`、`belongs_to` | 单标识符宏到配置宏、外部接口到子系统 |

导入 GraphML 时选择有向图，保留平行边。按 `kind` 着色，使用 `label` 显示节点名，使用 `uid` 关联 JSON。首次浏览建议筛选 `calls`、`registers` 和 `starts_thread`。Graphviz 2.43 的 `graphml2gv` 仅用于核对拓扑，该版本会忽略属性。需要字段时直接读取 GraphML 或 JSON。

## 在远端重建

本机只编辑和查看文件。通过 ssh-pool 将 `tools/codegraph/` 和脱敏的 `firmware/` 输入同步至 `opi` 独立临时目录，保持相对结构。只同步 BUILD.gn、C 文件与所需头文件。排除 `device_triples.h`，在副本中替换 Wi-Fi、NFC、示例设备配置的值和演示日志中的口令，保持原行号。不要上传整个工作区。比较已发布结果时同时同步 `docs/codegraph/` 的三个生成文件。

在远端项目根目录运行。实测环境为 Python 3.10.12、libclang 14、Linux aarch64。仅使用 Python 标准库与 libclang 共享库。若系统无法定位库，可将 `LIBCLANG` 指向共享库实际路径。

```sh
# 对照已发布文件，缺失或不同则退出 1，不覆盖原件
python3 tools/codegraph/generate.py --check

# 更新时生成到 docs/codegraph，也可用 --out 选择另一目录
python3 tools/codegraph/generate.py
python3 tools/codegraph/test_graph.py
python3 tools/codegraph/generate.py --check
xmllint --noout docs/codegraph/firmware.graphml docs/codegraph/overview.svg
sha256sum docs/codegraph/firmware.json docs/codegraph/firmware.graphml docs/codegraph/overview.svg
```

回传三个文件后比对 SHA-256。测试独立解码 GraphML 并逐项对比 JSON，核对典型路径、边端点、行号范围、配置隔离、重复生成与过期检测。源码行号或路径有意改变时，一并更新 [测试基准](../../tools/codegraph/test_graph.py) 和 [概览选取的路径](../../tools/codegraph/render.py)。

## 静态分析边界

- 解析器读取当前 GN 的字面量 `sources` 和首个 `include_dirs` 列表，用 C99、`STM32F407xx`、`__LITEOS_M__` 及仓库接口桩解析生产文件与主机测试。若 GN 改成条件源列表或动态表达式，需更新清单解析逻辑。
- 调用和类型引用来自 libclang。日志宏保留为宏引用，过滤桩内部辅助函数。普通宏通过预处理记录识别，补充单标识符配置别名。系统头文件或编译器版本改变可能影响展开结果。
- 入口识别覆盖当前 `APP_FEATURE_INIT` 桩、`osThreadNew` 及同一行内的 `entryTask`、`exitTask`、`cb`、`disconnect_cb` 赋值。未知间接调用保留 `indirect`，不猜测运行时目标。
- 该图反映静态引用。回调执行顺序、真实板级实现、设备联网和整机行为仍需另行验证。
