# 开发板专题协同约定

先读[项目章程](../AGENTS.md)。本专题唯一写范围是 `board-workspace/`，其他目录按项目原规则。本约定不额外授予实板、联网或派工权限。

## 文件与写范围

- 规格负责人：`specs/board-spec.md` 和 `specs/conflicts.md`。区分资料、实测与推断；原始资料不覆盖。
- 现场负责人：`live/` 按日期建报告，`live/raw/` 只增不改。日志命名 `live/raw/<主题>-<yyyyMMdd-HHmmss>.log`。
- 工具负责人：仅 `tools/` 脚本与说明。汇总者：维护 `README.md` 索引与本约定。

## 多步协同

1. 获准使用共享任务板时，用 `team_task_create` 建任务。派工单写绝对路径、独占写范围、依赖、验收判据和 `Timeline: tree=<id>; tasks=<ids>`。
2. `team_task_list` 查就绪项，`team_task_get` 查最新 revision，再 `team_task_update` 认领。多人不得同时写同一文件或占用同一串口。
3. 交接字段 `status / files / evidence / risks`，列命令、退出码、计数和未验证项。以日志原文为准，不伪报；完成后取最新 revision，用 `team_task_update` 标 `complete`。

## 串口边界

- 每次先取得明确授权。115200 8N1、无流控、DTR/RTS 保持 False。查询先收 1 秒清残留，再每次单发并收 4 秒。
- 只读白名单：`help task free memusage ifconfig date ls`，只允许无参数形式。`e`、`version` 在本次固件中不存在。
- 未获明确批准，禁止 `reboot`、`sys_led`、`ping`、`touch/mkdir/rm/cp/rmdir`、烧录、复位、改配置、联网、杀进程或安装驱动。禁止自行切换 DTR/RTS 或中断任务。
