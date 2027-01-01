"""Read the NLE board console without changing its configuration."""

import argparse
import json
import math
import re
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
ALLOWED = ("help", "task", "free", "memusage", "ifconfig", "date", "ls")
DENIED = {"reboot", "sys_led", "ping", "touch", "mkdir", "rm", "rmdir", "cp",
          "e", "kill", "version", "reset", "cat"}


def parse_queries(value):
    names = value.split(",")
    for name in names:
        if name in DENIED or name not in ALLOWED:
            raise argparse.ArgumentTypeError(f"query rejected: {name!r}")
    return names


def choose_port():
    try:
        from serial.tools import list_ports
        devices = list(list_ports.comports())
    except (ImportError, OSError):
        devices = []
    ports = [device.device for device in devices]
    if not ports and sys.platform == "win32":
        result = subprocess.run(
            ["powershell.exe", "-NoProfile", "-Command",
             "[System.IO.Ports.SerialPort]::GetPortNames()"],
            capture_output=True, text=True, timeout=5, check=True,
        )
        ports = result.stdout.splitlines()
    print("Ports:", ", ".join(ports) or "none")
    if len(devices) == 1 and devices[0].vid == 0x10C4 and devices[0].pid == 0xEA60:
        return devices[0].device
    raise ValueError("Confirm the board port and pass --port COMn")


def record(log, message):
    stamp = datetime.now().astimezone().isoformat(timespec="milliseconds")
    print(f"[{stamp}] {message}", file=log, flush=True)


def trace(log, direction, data):
    text = data.decode("utf-8", errors="backslashreplace")
    record(log, f"{direction} bytes={len(data)} hex={data.hex()} "
                f"UTF8={json.dumps(text, ensure_ascii=False)}")


def exchange(port, log, seconds, tx=b""):
    if tx:
        sent = port.write(tx)
        trace(log, "TX", tx[:sent])
        if sent != len(tx):
            raise OSError("partial serial write; stopped")
    deadline = time.monotonic() + seconds
    data = bytearray()
    try:
        while time.monotonic() < deadline:
            data.extend(port.read(max(1, port.in_waiting)))
    finally:
        trace(log, "RX", data)
    if data:
        text = data.decode("utf-8")
        if any(ord(c) < 32 and c not in "\r\n\t\b\x1b" for c in text):
            raise ValueError("non-text response; see raw hex")
    return data


def probe(args, log):
    import serial

    port = serial.Serial(port=None, baudrate=args.baud, bytesize=serial.EIGHTBITS,
                         parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE,
                         xonxoff=False, rtscts=False, dsrdtr=False,
                         timeout=0.05, write_timeout=1)
    port.port = args.port
    port.dtr = False
    port.rts = False
    record(log, f"OPEN {args.port} {args.baud} 8N1 flow=none DTR=False RTS=False")
    try:
        port.open()
        if args.queries:
            exchange(port, log, 1)
            for query in args.queries:
                exchange(port, log, 4, (query + "\r\n").encode("ascii"))
        elif not exchange(port, log, args.listen):
            exchange(port, log, 4, b"\r\n")
    finally:
        if port.is_open:
            port.close()
            record(log, "CLOSED")


def main():
    parser = argparse.ArgumentParser(
        description="Read OHOS console. If silent, default mode sends one CRLF.",
        allow_abbrev=False,
    )
    parser.add_argument("--port", help="COM7, or auto if the only port is CP210x")
    parser.add_argument("--baud", type=int, default=115200, help="default: 115200")
    parser.add_argument("--log-dir", type=Path, default=Path("live/raw"),
                        help="relative to board-workspace (default: live/raw)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--listen", type=float, default=10, help="initial seconds (default: 10)")
    mode.add_argument("--queries", type=parse_queries, metavar="LIST",
                      help="1s pre-read, 4s each; allowed: " + ",".join(ALLOWED))
    args = parser.parse_args()
    if args.baud <= 0 or not math.isfinite(args.listen) or args.listen <= 0:
        parser.error("--baud and --listen must be positive and finite")
    if not args.port:
        args.port = choose_port()
    if not re.fullmatch(r"COM[1-9][0-9]*", args.port, re.ASCII | re.IGNORECASE):
        parser.error("expected a Windows COM port, e.g. COM7")
    folder = (ROOT / args.log_dir).resolve()
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / datetime.now().strftime("serial-probe-%Y%m%d-%H%M%S.log")
    with path.open("x", encoding="utf-8", newline="\n") as log:
        print(path, flush=True)
        try:
            probe(args, log)
        except Exception as exc:
            record(log, f"ERROR {exc!r}")
            raise


if __name__ == "__main__":
    try:
        main()
    except (ImportError, OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"Probe failed: {error}")
