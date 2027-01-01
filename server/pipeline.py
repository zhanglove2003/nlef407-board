"""数据管道：遥测入库 -> 报警/状态事件判定 -> WebSocket 广播。

真实设备（阿里云 AMQP）与仿真器（Simulator）都走同一套 Pipeline.ingest()。
"""
from __future__ import annotations

import asyncio
import json
import logging
import threading
import time
from datetime import datetime, timezone
from typing import Any, Optional

from db import Database, utc_now_iso

LOG = logging.getLogger("coldchain.pipeline")

KIND_ALARM = "alarm"
KIND_NFC_UNLOCK = "nfc_unlock"
KIND_REMOTE_UNLOCK = "remote_unlock"
KIND_REARM = "rearm"
KIND_CONTROL = "control"

ALARM_TYPE_TEXT = {
    1: "温度超限",
    2: "湿度超限",
    3: "倾倒",
    4: "剧烈撞击",
}


# ---------------------------------------------------------------------------
# 时间与数值工具
# ---------------------------------------------------------------------------
def format_iso_z(dt: datetime) -> str:
    dt = dt.astimezone(timezone.utc)
    return dt.strftime("%Y-%m-%dT%H:%M:%S.") + f"{dt.microsecond // 1000:03d}Z"


def normalize_ts(value: Any) -> Optional[str]:
    """把设备自带时间规整为 ISO8601 UTC（带毫秒与 Z）；无法解析返回 None。"""
    if value is None:
        return None
    if isinstance(value, bool):
        return None
    if isinstance(value, (int, float)):
        try:
            sec = float(value)
            if sec > 1e12:  # 毫秒时间戳
                sec /= 1000.0
            return format_iso_z(datetime.fromtimestamp(sec, tz=timezone.utc))
        except (OverflowError, OSError, ValueError):
            return None
    if isinstance(value, str):
        text = value.strip()
        if not text:
            return None
        try:
            iso = text[:-1] + "+00:00" if text.endswith(("Z", "z")) else text
            dt = datetime.fromisoformat(iso)
            if dt.tzinfo is None:
                dt = dt.replace(tzinfo=timezone.utc)
            return format_iso_z(dt)
        except ValueError:
            return None
    return None


def to_float(value: Any) -> Optional[float]:
    if value is None or isinstance(value, bool):
        return None
    try:
        f = float(value)
    except (TypeError, ValueError):
        return None
    if f != f or f in (float("inf"), float("-inf")):
        return None
    return f


def to_int(value: Any, default: int = 0) -> int:
    if value is None or isinstance(value, bool):
        return default
    try:
        return int(round(float(value)))
    except (TypeError, ValueError):
        return default


def fmt_num(value: Optional[float], digits: int = 2) -> str:
    if value is None:
        return "--"
    v = round(float(value), digits)
    text = f"{v:.{digits}f}".rstrip("0").rstrip(".")
    return text if text not in ("", "-0") else "0"


# ---------------------------------------------------------------------------
# WebSocket 广播器（线程安全：任意线程调用 publish，实际发送在事件循环线程）
# ---------------------------------------------------------------------------
class Broadcaster:
    def __init__(self) -> None:
        self.clients: set[Any] = set()
        self.loop: Optional[asyncio.AbstractEventLoop] = None

    def bind_loop(self, loop: asyncio.AbstractEventLoop) -> None:
        self.loop = loop

    async def register(self, websocket: Any) -> None:
        self.clients.add(websocket)

    def unregister(self, websocket: Any) -> None:
        self.clients.discard(websocket)

    @staticmethod
    def dumps(frame: dict[str, Any]) -> str:
        return json.dumps(frame, ensure_ascii=False, separators=(",", ":"))

    async def broadcast_text(self, text: str) -> None:
        for ws in list(self.clients):
            try:
                await asyncio.wait_for(ws.send_text(text), timeout=2.0)
            except Exception:  # noqa: BLE001 - 断开/超时的客户端直接剔除
                self.clients.discard(ws)

    def publish(self, frame: dict[str, Any]) -> None:
        """线程安全广播：供同步线程（AMQP / Simulator / 同步 API）调用。"""
        loop = self.loop
        if loop is None or loop.is_closed() or not loop.is_running():
            return
        text = self.dumps(frame)
        try:
            asyncio.run_coroutine_threadsafe(self.broadcast_text(text), loop)
        except RuntimeError:
            pass

    async def publish_async(self, frame: dict[str, Any]) -> None:
        await self.broadcast_text(self.dumps(frame))


# ---------------------------------------------------------------------------
# 管道
# ---------------------------------------------------------------------------
# 远程控制后抑制重复状态跳变事件的有效期（秒）
REMOTE_EVENT_SUPPRESS_SEC = 10.0


class Pipeline:
    def __init__(self, database: Database, broadcaster: Broadcaster) -> None:
        self.db = database
        self.broadcaster = broadcaster
        self._lock = threading.Lock()
        self._last: Optional[dict[str, Any]] = None
        # (target_lock_state, expire_monotonic)：远程解锁/重新布防下发后，
        # 短时间内设备确认该状态不再重复记一条 NFC 解锁 / 重新布防日志。
        self._pending_remote_lock: Optional[tuple[int, float]] = None

    def restore(self) -> None:
        """启动时从数据库恢复最近一条遥测，用于状态跳变判定。"""
        with self._lock:
            self._last = self.db.get_last_telemetry()

    @property
    def last(self) -> Optional[dict[str, Any]]:
        return self._last

    # ------------------------------------------------------------- 遥测入库
    def ingest(self, params: dict[str, Any], ts: Any = None) -> tuple[dict[str, Any], list[dict[str, Any]]]:
        """接收一条设备属性字典（物模型标识符），入库并广播。返回 (TelemetryRow, 新增 AlarmRow 列表)。"""
        ts_norm = normalize_ts(ts) or utc_now_iso()
        row_in = {
            "ts": ts_norm,
            "temp_raw": to_float(params.get("temp_raw")),
            "temp_filtered": to_float(params.get("temp_filtered")),
            "humidity": to_float(params.get("humidity")),
            "tilt_angle": to_float(params.get("tilt_angle")),
            "accel_g": to_float(params.get("accel_g")),
            "lock_state": to_int(params.get("lock_state"), 0),
            "alarm_type": to_int(params.get("alarm_type"), 0),
            "buzzer_on": to_int(params.get("buzzer_on"), 0),
        }

        with self._lock:
            prev = self._last
            row = self.db.insert_telemetry(row_in)
            suppress_ls = self._consume_pending_remote_lock(int(row["lock_state"]))
            events = self._detect_events(prev, row, suppress_lock_state=suppress_ls)
            alarms = [self.db.insert_alarm(ev) for ev in events]
            self._last = row

        # 广播在锁外进行（publish 非阻塞）
        self.broadcaster.publish({"type": "telemetry", "data": row})
        for alarm in alarms:
            self.broadcaster.publish({"type": "alarm", "data": alarm})
        return row, alarms

    def _consume_pending_remote_lock(self, reported_ls: int) -> Optional[int]:
        """若存在未过期的远程目标锁状态且设备刚上报了同一状态，消费标记并返回被抑制的状态码。"""
        pending = self._pending_remote_lock
        if pending is None:
            return None
        target_ls, expire_at = pending
        if time.monotonic() > expire_at:
            self._pending_remote_lock = None
            return None
        if reported_ls == target_ls:
            self._pending_remote_lock = None
            return target_ls
        return None

    @staticmethod
    def _detect_events(
        prev: Optional[dict[str, Any]],
        row: dict[str, Any],
        suppress_lock_state: Optional[int] = None,
    ) -> list[dict[str, Any]]:
        prev_ls = int(prev["lock_state"]) if prev else 0
        prev_at = int(prev["alarm_type"]) if prev else 0
        ls = int(row["lock_state"])
        at = int(row["alarm_type"])
        ts = row["ts"]
        events: list[dict[str, Any]] = []

        if ls == 1 and (prev is None or prev_ls != 1 or prev_at != at):
            events.append({
                "ts": ts, "kind": KIND_ALARM, "lock_state": 1, "alarm_type": at,
                "message": Pipeline.alarm_message(at, row),
            })
        elif ls == 2 and prev_ls != 2:
            if suppress_lock_state != 2:
                events.append({
                    "ts": ts, "kind": KIND_NFC_UNLOCK, "lock_state": 2, "alarm_type": 0,
                    "message": "NFC 签收解锁",
                })
        elif ls == 0 and prev is not None and prev_ls in (1, 2):
            if suppress_lock_state != 0:
                msg = "报警解除，重新布防" if prev_ls == 1 else "重新布防"
                events.append({
                    "ts": ts, "kind": KIND_REARM, "lock_state": 0, "alarm_type": 0,
                    "message": msg,
                })
        return events

    @staticmethod
    def alarm_message(alarm_type: int, row: dict[str, Any]) -> str:
        if alarm_type == 1:
            temp = row.get("temp_filtered")
            if temp is None:
                temp = row.get("temp_raw")
            return f"温度超限：{fmt_num(temp)}℃"
        if alarm_type == 2:
            return f"湿度超限：{fmt_num(row.get('humidity'))}%"
        if alarm_type == 3:
            return f"倾倒：倾角 {fmt_num(row.get('tilt_angle'))}°"
        if alarm_type == 4:
            accel = row.get("accel_g")
            return f"剧烈撞击：合加速度 {fmt_num(accel, 3)}g"
        return f"报警触发（类型 {alarm_type}）"

    # ------------------------------------------------------------- 控制记录
    def record_control(self, sent: dict[str, Any]) -> list[dict[str, Any]]:
        """把 POST /api/control 的下发动作写入 alarm_logs 并广播。"""
        ts = utc_now_iso()
        with self._lock:
            last = self._last or {}
            cur_ls = int(last.get("lock_state") or 0)
        rows: list[dict[str, Any]] = []

        if "cmd_lock_state" in sent:
            val = int(sent["cmd_lock_state"])
            with self._lock:
                self._pending_remote_lock = (val, time.monotonic() + REMOTE_EVENT_SUPPRESS_SEC)
            if val == 2:
                rows.append({"ts": ts, "kind": KIND_REMOTE_UNLOCK, "lock_state": 2, "alarm_type": 0,
                             "message": "远程解锁（cmd_lock_state=2）"})
            else:
                rows.append({"ts": ts, "kind": KIND_REARM, "lock_state": 0, "alarm_type": 0,
                             "message": "远程重新布防（cmd_lock_state=0）"})

        parts: list[str] = []
        if "cmd_buzzer" in sent:
            parts.append("蜂鸣器测试鸣叫" if int(sent["cmd_buzzer"]) == 1 else "蜂鸣器消音")
        if "temp_max" in sent:
            parts.append(f"温度上限={fmt_num(float(sent['temp_max']))}℃")
        if "temp_min" in sent:
            parts.append(f"温度下限={fmt_num(float(sent['temp_min']))}℃")
        if "tilt_max" in sent:
            parts.append(f"倾角阈值={fmt_num(float(sent['tilt_max']))}°")
        if parts:
            rows.append({"ts": ts, "kind": KIND_CONTROL, "lock_state": cur_ls, "alarm_type": 0,
                         "message": "远程控制：" + "，".join(parts)})

        saved: list[dict[str, Any]] = []
        for r in rows:
            saved.append(self.db.insert_alarm(r))
        for r in saved:
            self.broadcaster.publish({"type": "alarm", "data": r})
        return saved