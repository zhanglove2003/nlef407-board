# 第一阶段验证记录 · CC1 sim-v1

**结果**　15 项测试通过。测试主机为 ssh-pool 目标 opi，连接池解析为 opi-cf。Linux aarch64，Python 3.10.12。使用隔离目录 `/tmp/ccsim.aMXKYSyT`，只同步两个新建目录的代码、协议和运行说明。下方哈希清单在生成本报告前取得，因此不含报告本身。

## 验证过程

- 本机仅编辑与只读核对。未打开 COM、发送设备命令、读取真实凭据、运行本机测试、编译、烧录或进行联网测试。
- 远端环境查询 `uname -sm` 和 `python3 --version` 返回 Linux aarch64 与 Python 3.10.12。Python importlib 查询未发现 tkinter、cbor2、PySide6、PyQt5，PATH 中未发现 dotnet、xvfb-run 或 wish。未安装依赖。
- 首次测试在尚无 wire.py 时出现 ModuleNotFoundError，退出 1。协议与模拟设备就绪后首批 11 项测试通过。GUI 接入后 12 项通过，增补边界测试后最终 15 项通过。
- 协议帧、错误路径、事务、模拟断电、分片与回滚均通过内存端点实跑。模拟故障通过主动丢包与中断函数触发，不测真实时延。模拟器示例在丢失 ACK 后重试一次，版本为 1，联网测试调用计数为 0。
- GUI 的独立字段转换函数在远端无 Tk 的情况下测试。静态检查覆盖语法树、四组页面与字段注册表、主要操作方法和直接依赖。未运行 WPF、Windows 进程或 Tk 窗口。未验证 Windows 外观、DPI、串口选择、对话框和按钮点击。脚本无打包构建结果。
- 本阶段仅在 opi 运行 Python 离线测试。未执行鸿蒙固件构建、交叉编译或真机测试。

## 最终远端命令和输出

```sh
set -eu
cd /tmp/ccsim.aMXKYSyT/tools/serial-config
python3 -B -m unittest -v test_serial
python3 -B simulator.py
python3 -B -c 'import ast,pathlib; paths=sorted(pathlib.Path(".").glob("*.py")); print("AST", [str(p) for p in paths if ast.parse(p.read_text())])'
sha256sum *.py start.cmd README.md ../../protocol/serial-config/*
```

标准错误（unittest 输出）

```text
test_commit_is_offline_and_duplicate_tx_is_idempotent (test_serial.Simulation) ... ok
test_conflict_and_abort (test_serial.Simulation) ... ok
test_large_and_invalid_parts (test_serial.Simulation) ... ok
test_loss_crc_duplicate_ack_and_timeout (test_serial.Simulation) ... ok
test_power_interruption (test_serial.Simulation) ... ok
test_raw_frame_crc_failure_never_changes_state (test_serial.Simulation) ... ok
test_rollback_and_reset (test_serial.Simulation) ... ok
test_tampered_preview_and_bad_fragment (test_serial.Simulation) ... ok
test_template_and_private_fields (test_serial.Simulation) ... ok
test_version_and_capability (test_serial.Simulation) ... ok
test_corruption_resync (test_serial.WireTests) ... ok
test_crc_and_cbor (test_serial.WireTests) ... ok
test_gui_field_conversions_without_tk (test_serial.WireTests) ... ok
test_gui_static_boundary (test_serial.WireTests) ... ok
test_vector (test_serial.WireTests) ... ok

----------------------------------------------------------------------
Ran 15 tests in 0.109s

OK
```

标准输出

```text
Profile: sim-v1
Preview: {'period': [2, 5]}
Revision: 1 retries: 1
Commit state: COMMITTED
Network test invocations: 0
AST ['gui.py', 'simulator.py', 'test_serial.py', 'wire.py']
7b58dce7028e11a04ce18d42471bee4b44014cdbe6a9c03e4b5891ef5c06ea5e  gui.py
54753e5c9071ec499c1e03babb93dfb232ce804a20cd9c2d4f68fce09c901633  simulator.py
7ee1464a85aa1d40475f028f927925b898b98b5f18cac2efbcec467c8962e04c  test_serial.py
8a181ad48c5769eca56f683690e38287825c9dee2447ba4bac888b511f2985a0  wire.py
6838ef8016fd87be85d5d1ad0ecec052982dcbee9c521b4879a2e6f4125bef2e  start.cmd
e9c619442cc532dec817a368c14ed196ed459df144d85885d00d839862c016e4  README.md
6ff15a550a695ba806334be84edd57f3d7afc6136b5e8d43bf7074c662cff1c6  ../../protocol/serial-config/README.md
ec9342ad1bcdac276ae1db8152e31a4dc9ce178fa9847b352299076704b35273  ../../protocol/serial-config/registry.json
4a077882d81e390a950a89cb5a75151541aa57186a40b829a092c3c93027729d  ../../protocol/serial-config/vectors.json
```

合并命令退出码为 0。测试和模拟器执行时未生成字节码缓存。

## 后续需批准和执行

1. 在获准的 Windows 验证环境检查启动、中文显示、高 DPI、COM 枚举、端口禁用提示、确认框与模板文件对话框，分别核对读回、撤销、回滚和重置。
2. 固件集成前完成真实配对、加密、防重放及凭据保护方案与跨语言测试向量。模拟配置档绝不能直接用作实板协议。
3. 经单独批准，使用远程香橙派工具链构建。断电测试、USB 拔插、物理确认、掉电持久化、实板写入、射频静默和真实联网均未执行。
