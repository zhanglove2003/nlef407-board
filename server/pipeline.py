"""数据管道：遥测入库 -> 报警/状态事件判定 -> WebSocket 广播。

真实设备（阿里云 AMQP）与仿真器（Simulator）都走同一套 Pipeline.ingest()。
"""
from __future__ import annotations

import asyncio
import json
import logging
import threading
import time
import uuid
from datetime import datetime, timezone
from typing import Any, Optional

from db import COMMAND_STATUS, Database, utc_now_iso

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
    except (TypeError, ValueError, OverflowError):
        return None
    if f != f or f in (float("inf"), float("-inf")):
        return None
    return f


def to_int(value: Any, default: int = 0) -> int:
    if value is None or isinstance(value, bool):
        return default
    try:
        return int(round(float(value)))
    except (TypeError, ValueError, OverflowError):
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
# 仅对不携带回执的旧设备或拆帧状态使用短时兜底，带 ID 的回执直接按原请求归因。
REMOTE_EVENT_SUPPRESS_SEC = 10.0
MUSIC_KEYS = ("music_state", "music_track_id", "music_volume")
OUTPUT_KEYS = ("boot_id", "state_version", "led_state", "fan_state", "manual_active", *MUSIC_KEYS)
ENV_KEYS = ("temp_raw", "temp_filtered", "humidity")
MOTION_KEYS = ("tilt_angle", "accel_g")
LOCK_KEYS = ("lock_state", "alarm_type", "buzzer_on")
THRESHOLD_KEYS = ("temp_min", "temp_max")
DISPATCH_FAILED = "云端下发失败，设备未收到命令"


def _extra(params: dict[str, Any], receipt: Optional[dict[str, Any]] = None) -> dict[str, Any]:
    # 没有完整回执时留空 ID，避免界面把缺省的结果 0 当成 accepted。
    return {
        **{k: to_int(params.get(k)) for k in OUTPUT_KEYS if k != "music_track_id"},
        "music_track_id": str(params.get("music_track_id") or ""),
        "cmd_id": receipt["cmd_id"] if receipt else "",
        "cmd_result": receipt["result"] if receipt else 0,
        "cmd_reason": receipt["reason"] if receipt else 0,
    }


def _music(row: dict[str, Any]) -> dict[str, Any]:
    return {"state": row["music_state"], "track_id": row["music_track_id"],
            "volume": row["music_volume"], "ts": row.get("state_ts") or row["ts"]}


class Pipeline:
    def __init__(self, database: Database, broadcaster: Broadcaster) -> None:
        self.db = database
        self.broadcaster = broadcaster
        self._lock = threading.Lock()
        self._last: Optional[dict[str, Any]] = None
        # (target_lock_state, expire_monotonic, cmd_id)：远程解锁/重新布防下发后，
        # 短时间内设备确认该状态不再重复记一条 NFC 解锁 / 重新布防日志。
        self._pending_remote_lock: Optional[tuple[int, float, str]] = None

    def restore(self) -> None:
        """启动时从数据库恢复最近一条遥测，用于状态跳变判定。"""
        with self._lock:
            self._last = self.db.get_last_telemetry()
            if self._last is not None:
                self._last.update(_extra({}))

    @property
    def last(self) -> Optional[dict[str, Any]]:
        return self._last

    @property
    def music(self) -> dict[str, Any]:
        return _music(self._last or {**_extra({}), "ts": utc_now_iso()})

    def _receipt(self, params: dict[str, Any], ts: str) -> tuple[Optional[dict[str, Any]], Optional[int]]:
        """返回原始 WS 回执及对应的锁目标；不把持久化的请求内容放到回执中。"""
        cmd_id = str(params.get("cmd_id") or "")
        if not cmd_id or params.get("cmd_result") is None:
            return None, None
        result = to_float(params["cmd_result"])
        if result not in COMMAND_STATUS:
            LOG.warning("忽略未知命令回执结果: %r", params["cmd_result"])
            return None, None
        result = int(result)
        status = COMMAND_STATUS[result]
        reason = to_float(params.get("cmd_reason", 0))
        if reason not in range(9):
            LOG.warning("忽略非法命令回执 cmd_reason=%r", params.get("cmd_reason"))
            return None, None
        reason = int(reason)
        now = time.time()
        command = self.db.update_command_status(cmd_id, status, reason, now)
        self.db.insert_audit(now, "", "receipt", cmd_id, status)

        # commands 以 cmd_id 为主键，云失败、并发下发和进程重启都不会丢失原动作。
        target = command["payload"].get("cmd_lock_state")
        pending = self._pending_remote_lock
        if pending and pending[2] == cmd_id and (result in (2, 3) or to_int(params.get("lock_state"), -1) == target):
            self._pending_remote_lock = None
        if result == 1 and target is not None and "lock_state" not in params:
            # 先有回执、后有无 ID 的独立锁状态帧。
            self._pending_remote_lock = (target, time.monotonic() + REMOTE_EVENT_SUPPRESS_SEC, cmd_id)
        if not command["payload"] and result in (1, 5):
            # 没有原请求的外部回执不能证明本地 NFC 签收。
            target = 2
        frame = {"cmd_id": cmd_id, "request_id": command["request_id"], "status": status,
                 "result": result, "reason": reason, "ts": ts}
        return frame, target

    # ------------------------------------------------------------- 遥测入库
    def ingest(self, params: dict[str, Any], ts: Any = None) -> tuple[dict[str, Any], list[dict[str, Any]]]:
        """接收一条设备属性字典（物模型标识符），入库并广播。返回 (TelemetryRow, 新增 AlarmRow 列表)。"""
        ts_norm = normalize_ts(ts) or utc_now_iso()
        with self._lock:
            prev = self._last
            receipt, suppress_ls = self._receipt(params, ts_norm)
            # 只有真实温湿度值推进有效采样时间。运动、锁和输出增量另记状态时间，
            # 不把旧温湿度补成新样本，也不在尚无样本时制造时间戳。
            env = {k: to_float(params.get(k)) for k in ENV_KEYS}
            has_sample = any(value is not None for value in env.values())
            has_outputs = any(k in params for k in (*LOCK_KEYS, *MOTION_KEYS, *OUTPUT_KEYS, *THRESHOLD_KEYS))
            merged = {**(prev or {}), **params}
            lock = {k: to_int(merged.get(k)) for k in LOCK_KEYS}
            if has_sample:
                motion = {k: to_float(params.get(k)) for k in MOTION_KEYS}
                row = self.db.insert_telemetry({"ts": ts_norm, **env, **motion, **lock})
            else:
                motion = {k: to_float(merged.get(k)) for k in MOTION_KEYS}
                base = prev or {"id": 0, "ts": None, **dict.fromkeys(ENV_KEYS)}
                row = {**base, **motion, **lock, "state_ts": ts_norm}
            row.update(_extra(merged if receipt or not has_sample else params, receipt))
            # 只信设备实际上报的阈值，不把未确认的下行请求当作生效配置。
            for key in THRESHOLD_KEYS:
                value = to_float(merged.get(key))
                if value is not None and -40 <= value <= 125:
                    row[key] = value
            alarms = []
            if "lock_state" in params or "alarm_type" in params:
                if not receipt and "lock_state" in params:
                    suppress_ls = self._consume_pending_remote_lock(row["lock_state"])
                events = self._detect_events(prev, row, suppress_lock_state=suppress_ls)
                alarms = [self.db.insert_alarm(ev) for ev in events]
            if has_sample or has_outputs or receipt:
                self._last = row
            previous = prev or _extra({})
            music_changed = any(row[k] != previous[k] for k in MUSIC_KEYS)

        # 广播在锁外进行（publish 非阻塞）
        if has_sample or has_outputs:
            self.broadcaster.publish({"type": "telemetry", "data": row})
        for alarm in alarms:
            self.broadcaster.publish({"type": "alarm", "data": alarm})
        if receipt:
            self.broadcaster.publish({"type": "command", "cmd": receipt})
        if music_changed:
            self.broadcaster.publish({"type": "music", "music": _music(row)})
        return row, alarms

    def _consume_pending_remote_lock(self, reported_ls: int) -> Optional[int]:
        """若存在未过期的远程目标锁状态且设备刚上报了同一状态，消费标记并返回被抑制的状态码。"""
        pending = self._pending_remote_lock
        if pending is None:
            return None
        target_ls, expire_at, _cmd_id = pending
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
        ts = row.get("state_ts") or row["ts"]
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
    def record_control(self, sent: dict[str, Any], request_id: str = "", device: str = "",
                       cmd_id: Optional[str] = None, *, log_actions: bool = True) -> list[dict[str, Any]]:
        """先登记 pending，防止同步回执被覆盖；旧调用仍直接记录操作日志。"""
        cmd_id = cmd_id or sent.get("cmd_id") or uuid.uuid4().hex[:16]
        sent["cmd_id"] = cmd_id
        request_id = request_id or str(uuid.uuid4())
        with self._lock:
            command = self.db.upsert_command(cmd_id, request_id, device, sent, "pending", 0, time.time())
            if command["request_id"] != request_id:
                return []  # 同一 cmd_id 的重试不能再次写远程操作日志
            if "cmd_lock_state" in sent:
                deadline = time.monotonic() + REMOTE_EVENT_SUPPRESS_SEC
                self._pending_remote_lock = (int(sent["cmd_lock_state"]), deadline, cmd_id)
        return self.finish_control(sent, True, request_id)["alarms"] if log_actions else []

    def finish_control(self, sent: dict[str, Any], ok: bool, request_id: str = "") -> dict[str, Any]:
        """与设备回执串行判定下发结果，返回实际状态，保留原请求的告警记录。"""
        cmd_id = sent["cmd_id"]
        with self._lock:
            command = self.db.get_command(cmd_id)
            if not command and not ok:
                command = self.db.upsert_command(cmd_id, request_id, "", sent, "pending", 0, time.time())
            matches = bool(command and (not request_id or command["request_id"] == request_id))
            changed = False
            if not ok:
                now = time.time()
                if matches and command["status"] == "pending":
                    command = self.db.update_command_status(cmd_id, "failed", None, now)
                    changed = command["status"] == "failed"
                if changed:
                    # 仅撤销无 ID 的猜测；迟到的具名回执仍按 commands.payload 归因。
                    if self._pending_remote_lock and self._pending_remote_lock[2] == cmd_id:
                        self._pending_remote_lock = None
                    # 只投递；在释放锁前入队，以免失败帧排到随后抵达的真实回执之后。
                    self.broadcaster.publish({"type": "command", "cmd": {
                        "cmd_id": cmd_id, "request_id": command["request_id"], "status": "failed",
                        "result": None, "reason": None, "detail": DISPATCH_FAILED, "ts": utc_now_iso(),
                    }})
                audit = DISPATCH_FAILED if changed else "保留原命令状态: " + str(command["status"])
                self.db.insert_audit(now, "", "dispatch", cmd_id, audit)
            cur_ls = int((self._last or {}).get("lock_state") or 0)
        command = command or {}
        return {
            "cmd_id": cmd_id, "request_id": command.get("request_id", request_id),
            "status": command.get("status"), "reason": command.get("reason"),
            "changed_to_failed": changed,
            "alarms": self._log_control(sent, cur_ls) if ok and matches else [],
        }

    def _log_control(self, sent: dict[str, Any], cur_ls: int) -> list[dict[str, Any]]:
        ts = utc_now_iso()
        rows: list[dict[str, Any]] = []

        if "cmd_lock_state" in sent:
            val = int(sent["cmd_lock_state"])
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
