"""SQLite 存储层（标准库 sqlite3）。

默认数据库文件：server/data/coldchain.db，可用环境变量 DB_PATH 覆盖。
表：
  - telemetry  : 设备上报的遥测数据（温湿度、倾角、合加速度、锁状态、报警类型、蜂鸣器）
  - alarm_logs : 报警触发、NFC 签收解锁、远程解锁、重新布防、远程控制记录
  - commands   : 每个应用命令 ID 的最新状态
  - audit_log  : 控制、流请求与设备回执历史
"""
from __future__ import annotations

import json
import logging
import os
import sqlite3
import threading
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Optional

SERVER_DIR = Path(__file__).resolve().parent
DEFAULT_DB_PATH = SERVER_DIR / "data" / "coldchain.db"

TELEMETRY_COLUMNS = (
    "id",
    "ts",
    "temp_raw",
    "temp_filtered",
    "humidity",
    "tilt_angle",
    "accel_g",
    "lock_state",
    "alarm_type",
    "buzzer_on",
)
ALARM_COLUMNS = ("id", "ts", "kind", "lock_state", "alarm_type", "message")
COMMAND_STATUS = {
    0: "accepted", 1: "applied", 2: "rejected", 3: "expired", 4: "timeout", 5: "duplicate",
}

SCHEMA = """
CREATE TABLE IF NOT EXISTS telemetry (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    ts            TEXT    NOT NULL,
    temp_raw      REAL,
    temp_filtered REAL,
    humidity      REAL,
    tilt_angle    REAL,
    accel_g       REAL,
    lock_state    INTEGER NOT NULL DEFAULT 0,
    alarm_type    INTEGER NOT NULL DEFAULT 0,
    buzzer_on     INTEGER NOT NULL DEFAULT 0,
    received_at   TEXT
);
CREATE INDEX IF NOT EXISTS idx_telemetry_ts ON telemetry (ts);
CREATE INDEX IF NOT EXISTS idx_telemetry_ts_id ON telemetry (ts, id);

CREATE TABLE IF NOT EXISTS alarm_logs (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    ts          TEXT    NOT NULL,
    kind        TEXT    NOT NULL,
    lock_state  INTEGER NOT NULL DEFAULT 0,
    alarm_type  INTEGER NOT NULL DEFAULT 0,
    message     TEXT    NOT NULL DEFAULT '',
    received_at TEXT
);
CREATE INDEX IF NOT EXISTS idx_alarm_logs_ts ON alarm_logs (ts);
CREATE INDEX IF NOT EXISTS idx_alarm_logs_kind ON alarm_logs (kind);

CREATE TABLE IF NOT EXISTS commands (
    cmd_id TEXT PRIMARY KEY, request_id TEXT, device TEXT, payload TEXT,
    status TEXT, reason INTEGER, created_ts REAL, updated_ts REAL
);
CREATE INDEX IF NOT EXISTS idx_commands_created ON commands (created_ts);

CREATE TABLE IF NOT EXISTS audit_log (
    id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL, ip TEXT,
    action TEXT, cmd_id TEXT, result TEXT
);
"""


def utc_now_iso() -> str:
    """当前 UTC 时间，ISO8601 带毫秒与 Z 后缀，例如 2026-01-01T12:00:00.000Z。"""
    now = datetime.now(timezone.utc)
    return now.strftime("%Y-%m-%dT%H:%M:%S.") + f"{now.microsecond // 1000:03d}Z"


def resolve_db_path(path: Optional[str | os.PathLike] = None) -> Path:
    if path:
        return Path(path).expanduser()
    env = os.environ.get("DB_PATH") or os.environ.get("COLDCHAIN_DB") or ""
    if env.strip():
        return Path(env.strip()).expanduser()
    return DEFAULT_DB_PATH


class Database:
    """线程安全的 SQLite 封装：每次操作独立连接，WAL 模式，写操作串行化。"""

    def __init__(self, path: Optional[str | os.PathLike] = None) -> None:
        self.path = resolve_db_path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.RLock()
        self._init_schema()

    # ------------------------------------------------------------------ 基础
    def _connect(self) -> sqlite3.Connection:
        conn = sqlite3.connect(str(self.path), timeout=15, check_same_thread=False)
        conn.row_factory = sqlite3.Row
        # 说明：默认的 DELETE/WAL 日志模式在部分 Windows 沙箱/重定向文件系统上提交会失败
        # （报 "no such table"、主库保持 0 字节），TRUNCATE 模式在这些环境与普通磁盘上均可用，
        # 仍保留完整回滚日志。可用 DB_JOURNAL_MODE 覆盖（例如服务器上改为 WAL）。
        mode = (os.environ.get("DB_JOURNAL_MODE") or "TRUNCATE").strip().upper()
        if mode not in ("DELETE", "TRUNCATE", "PERSIST", "MEMORY", "WAL", "OFF"):
            mode = "TRUNCATE"
        try:
            conn.execute(f"PRAGMA journal_mode={mode}")
        except sqlite3.OperationalError:
            try:
                conn.execute("PRAGMA journal_mode=TRUNCATE")
            except sqlite3.OperationalError:
                pass
        conn.execute("PRAGMA synchronous=NORMAL")
        conn.execute("PRAGMA busy_timeout=15000")
        return conn

    def _init_schema(self) -> None:
        with self._lock, closing(self._connect()) as conn:
            conn.executescript(SCHEMA)
            conn.commit()

    # ------------------------------------------------------------------ 写入
    def insert_telemetry(self, row: dict[str, Any]) -> dict[str, Any]:
        """插入一条遥测，返回带自增 id 的 TelemetryRow 字典。"""
        ts = row.get("ts") or utc_now_iso()
        values = (
            ts,
            _opt_float(row.get("temp_raw")),
            _opt_float(row.get("temp_filtered")),
            _opt_float(row.get("humidity")),
            _opt_float(row.get("tilt_angle")),
            _opt_float(row.get("accel_g")),
            _opt_int(row.get("lock_state"), 0),
            _opt_int(row.get("alarm_type"), 0),
            _opt_int(row.get("buzzer_on"), 0),
            utc_now_iso(),
        )
        with self._lock, closing(self._connect()) as conn:
            cur = conn.execute(
                "INSERT INTO telemetry (ts, temp_raw, temp_filtered, humidity, tilt_angle, accel_g,"
                " lock_state, alarm_type, buzzer_on, received_at) VALUES (?,?,?,?,?,?,?,?,?,?)",
                values,
            )
            conn.commit()
            new_id = int(cur.lastrowid)
        return {
            "id": new_id,
            "ts": ts,
            "temp_raw": values[1],
            "temp_filtered": values[2],
            "humidity": values[3],
            "tilt_angle": values[4],
            "accel_g": values[5],
            "lock_state": values[6],
            "alarm_type": values[7],
            "buzzer_on": values[8],
        }

    def insert_alarm(self, row: dict[str, Any]) -> dict[str, Any]:
        """插入一条报警/事件记录，返回带自增 id 的 AlarmRow 字典。"""
        ts = row.get("ts") or utc_now_iso()
        values = (
            ts,
            str(row.get("kind") or "alarm"),
            _opt_int(row.get("lock_state"), 0),
            _opt_int(row.get("alarm_type"), 0),
            str(row.get("message") or ""),
            utc_now_iso(),
        )
        with self._lock, closing(self._connect()) as conn:
            cur = conn.execute(
                "INSERT INTO alarm_logs (ts, kind, lock_state, alarm_type, message, received_at)"
                " VALUES (?,?,?,?,?,?)",
                values,
            )
            conn.commit()
            new_id = int(cur.lastrowid)
        return {
            "id": new_id,
            "ts": values[0],
            "kind": values[1],
            "lock_state": values[2],
            "alarm_type": values[3],
            "message": values[4],
        }

    # ------------------------------------------------------------ 命令与审计
    def upsert_command(self, cmd_id: str, request_id: str, device: str, payload_json: str | dict[str, Any],
                       status: str, reason: Optional[int], ts: float) -> dict[str, Any]:
        """原子推进状态，不改原请求及动作。重复或乱序回执仅保留在审计历史。"""
        if status not in ("pending", "failed") and status not in COMMAND_STATUS.values():
            raise ValueError(f"未知命令状态: {status}")
        if isinstance(payload_json, dict):
            payload_json = json.dumps(payload_json, ensure_ascii=False, separators=(",", ":"))
        with self._lock, closing(self._connect()) as conn, conn:
            if status == "failed":
                conn.execute(
                    "UPDATE commands SET status='failed',reason=NULL,updated_ts=?"
                    " WHERE cmd_id=? AND status='pending'", (ts, cmd_id),
                )
            else:
                # 首次设备回执可取代云端占位（即使丢了 applied 只收到 timeout）。
                # 已有设备终态时，仅允许原 applied 被其租约 timeout 事件推进。
                conn.execute(
                    """INSERT INTO commands (cmd_id,request_id,device,payload,status,reason,created_ts,updated_ts)
                       VALUES (?,?,?,?,?,?,?,?) ON CONFLICT(cmd_id) DO UPDATE SET
                           status=excluded.status,reason=excluded.reason,updated_ts=excluded.updated_ts
                       WHERE (commands.status IN ('pending','failed') AND excluded.status NOT IN ('pending','duplicate'))
                          OR (commands.status='accepted' AND excluded.status IN ('applied','rejected','expired'))
                          OR (commands.status='applied' AND excluded.status='timeout')""",
                    (cmd_id, request_id, device, payload_json, status, reason, ts, ts),
                )
            row = conn.execute("SELECT * FROM commands WHERE cmd_id=?", (cmd_id,)).fetchone()
            if row is None:
                raise ValueError("写入 failed 前必须登记 pending")
            return _command_dict(row)

    def update_command_status(self, cmd_id: str, status: str, reason: Optional[int], ts: float) -> dict[str, Any]:
        """允许未知 ID 首次上报，duplicate 仅在首次时建行。"""
        return self.upsert_command(cmd_id, "", "", "{}", status, reason, ts)

    def get_command(self, cmd_id: str) -> Optional[dict[str, Any]]:
        with self._lock, closing(self._connect()) as conn:
            row = conn.execute("SELECT * FROM commands WHERE cmd_id=?", (cmd_id,)).fetchone()
        return _command_dict(row) if row else None

    def list_commands(self, limit: int = 50) -> list[dict[str, Any]]:
        with self._lock, closing(self._connect()) as conn:
            rows = conn.execute("SELECT * FROM commands ORDER BY created_ts DESC, rowid DESC LIMIT ?",
                                (max(1, min(500, int(limit))),)).fetchall()
        return [_command_dict(row) for row in rows]

    def insert_audit(self, ts: float, ip: str, action: str, cmd_id: str, result: str) -> None:
        try:
            with self._lock, closing(self._connect()) as conn, conn:
                conn.execute("INSERT INTO audit_log (ts,ip,action,cmd_id,result) VALUES (?,?,?,?,?)",
                             (ts, ip, action, cmd_id, result))
        except (sqlite3.Error, OSError):
            logging.getLogger(__name__).exception("写入审计记录失败")

    def list_audit(self, limit: int = 100) -> list[dict[str, Any]]:
        with self._lock, closing(self._connect()) as conn:
            rows = conn.execute("SELECT * FROM audit_log ORDER BY id DESC LIMIT ?", (max(1, int(limit)),))
            return [dict(row) for row in rows]

    # ------------------------------------------------------------------ 查询
    def query_history(self, limit: int = 50) -> list[dict[str, Any]]:
        """最近 limit 条遥测，按时间升序（旧 -> 新）。"""
        limit = max(1, int(limit))
        with self._lock, closing(self._connect()) as conn:
            rows = conn.execute(
                "SELECT id, ts, temp_raw, temp_filtered, humidity, tilt_angle, accel_g,"
                " lock_state, alarm_type, buzzer_on FROM telemetry"
                " ORDER BY ts DESC, id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        items = [_telemetry_dict(r) for r in rows]
        items.reverse()
        return items

    def query_alarms(self, limit: int = 100) -> list[dict[str, Any]]:
        """报警/事件记录，按时间倒序（新 -> 旧）。"""
        limit = max(1, int(limit))
        with self._lock, closing(self._connect()) as conn:
            rows = conn.execute(
                "SELECT id, ts, kind, lock_state, alarm_type, message FROM alarm_logs"
                " ORDER BY ts DESC, id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [_alarm_dict(r) for r in rows]

    def get_last_telemetry(self) -> Optional[dict[str, Any]]:
        with self._lock, closing(self._connect()) as conn:
            row = conn.execute(
                "SELECT id, ts, temp_raw, temp_filtered, humidity, tilt_angle, accel_g,"
                " lock_state, alarm_type, buzzer_on FROM telemetry"
                " ORDER BY ts DESC, id DESC LIMIT 1"
            ).fetchone()
        return _telemetry_dict(row) if row else None

    def count_telemetry(self) -> int:
        with self._lock, closing(self._connect()) as conn:
            row = conn.execute("SELECT COUNT(*) AS n FROM telemetry").fetchone()
        return int(row["n"]) if row else 0

    def last_ts(self) -> Optional[str]:
        with self._lock, closing(self._connect()) as conn:
            row = conn.execute("SELECT ts FROM telemetry ORDER BY ts DESC, id DESC LIMIT 1").fetchone()
        return str(row["ts"]) if row else None


# ---------------------------------------------------------------------- 工具
def _command_dict(row: sqlite3.Row) -> dict[str, Any]:
    item = dict(row)
    item["payload"] = json.loads(item["payload"] or "{}")
    return item


def _opt_float(value: Any) -> Optional[float]:
    if value is None or isinstance(value, bool):
        return None
    try:
        f = float(value)
    except (TypeError, ValueError):
        return None
    if f != f or f in (float("inf"), float("-inf")):
        return None
    return f


def _opt_int(value: Any, default: int = 0) -> int:
    if value is None or isinstance(value, bool):
        return default
    try:
        return int(float(value))
    except (TypeError, ValueError):
        return default


def _r2(value: Any) -> Optional[float]:
    if value is None:
        return None
    return round(float(value), 2)


def _r3(value: Any) -> Optional[float]:
    if value is None:
        return None
    return round(float(value), 3)


def _telemetry_dict(row: sqlite3.Row) -> dict[str, Any]:
    return {
        "id": int(row["id"]),
        "ts": row["ts"],
        "temp_raw": _r2(row["temp_raw"]),
        "temp_filtered": _r2(row["temp_filtered"]),
        "humidity": _r2(row["humidity"]),
        "tilt_angle": _r2(row["tilt_angle"]),
        "accel_g": _r3(row["accel_g"]),
        "lock_state": int(row["lock_state"]),
        "alarm_type": int(row["alarm_type"]),
        "buzzer_on": int(row["buzzer_on"]),
    }


def _alarm_dict(row: sqlite3.Row) -> dict[str, Any]:
    return {
        "id": int(row["id"]),
        "ts": row["ts"],
        "kind": row["kind"],
        "lock_state": int(row["lock_state"]),
        "alarm_type": int(row["alarm_type"]),
        "message": row["message"],
    }


if __name__ == "__main__":  # 简单自测
    import tempfile

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        d = Database(Path(td) / "t.db")
        r1 = d.insert_telemetry({"ts": utc_now_iso(), "temp_raw": 25.44, "temp_filtered": 25.2,
                                 "humidity": 58.6, "tilt_angle": 3.5, "accel_g": 1.012,
                                 "lock_state": 0, "alarm_type": 0, "buzzer_on": 0})
        r2 = d.insert_telemetry({"ts": utc_now_iso(), "temp_raw": 31.0, "lock_state": 1,
                                 "alarm_type": 1, "buzzer_on": 1})
        a = d.insert_alarm({"ts": utc_now_iso(), "kind": "alarm", "lock_state": 1,
                            "alarm_type": 1, "message": "温度超限：31℃"})
        print(json.dumps({"r1": r1, "r2": r2, "a": a,
                          "history": d.query_history(10), "alarms": d.query_alarms(10),
                          "count": d.count_telemetry(), "last_ts": d.last_ts()},
                         ensure_ascii=False))
