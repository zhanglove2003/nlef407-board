# 串口探测（Windows，Python 3.8+，pyserial 3.5）

在 `board-workspace/` 下用 `python -B tools/serial_probe.py --help` 查看参数。只有获得本次实板收发授权并确认独占正确串口后，才可使用以下模式。
- `python tools/serial_probe.py --port COM7 --baud 115200 --listen 10`：无输出才发一次 CRLF，再收 4 秒；不是纯被动监听器。
- `python tools/serial_probe.py --port COM7 --queries help,task,free,memusage,ifconfig,date,ls`：先收 1 秒，再逐条发送并各收 4 秒。只接受这些无参数命令；`ls` 不附带路径。
- 省略 `--port` 仅在枚举到唯一的 10C4:EA60 端口时自动选用。8N1、无流控，开口前设 DTR/RTS=False；不操作复位、烧录、配置或网络。
- `--log-dir live/raw` 相对于专题目录；日志独占新建，不覆盖同名文件。接收异常先核对十六进制，不自动换波特率。
