"""本地仿真器（SIMULATOR=1 或无云凭据回退时启用）。

每 500ms 生成一条仿真遥测：温度在 2~30℃ 区间附近漂移，周期性越界（超温 / 倾倒 / 撞击）
触发报警并点亮蜂鸣器，之后降温恢复 -> 模拟 NFC 签收解锁(lock_state=2) -> 重新布防(0)。
数据通过与真实设备完全相同的 Pipeline.ingest() 入库并广播到 WebSocket。
"""
from __future__ import annotations

import logging
import math
import random
import threading
import time
import uuid
from collections import deque
from typing import Any, Iterable, Optional

from db import utc_now_iso

LOG = logging.getLogger("coldchain.simulator")
PERIPHERAL_ACTIONS = ("cmd_lock_state", "cmd_buzzer", "temp_max", "temp_min", "tilt_max", "cmd_led", "cmd_fan")


class Simulator(threading.Thread):
    def __init__(
        self,
        pipeline: Any,
        interval: float = 0.5,
        temp_min: float = 2.0,
        temp_max: float = 30.0,
        tilt_max: float = 35.0,
        manual_timeout_ms: int = 60000,
        track_ids: Iterable[str] = (),
        stream_available: bool = True,
    ) -> None:
        super().__init__(daemon=True, name="coldchain-simulator")
        self.pipeline = pipeline
        self.interval = float(interval)
        self._stop_event = threading.Event()
        self._lock = threading.Lock()

        # 可被远程控制修改的阈值
        self.temp_min = float(temp_min)
        self.temp_max = float(temp_max)
        self.tilt_max = float(tilt_max)

        # 物理量状态
        self.tick = 0
        self.cycle = 0
        self.phase = "normal"  # normal / overheat / tilt / impact / cool / unlocked
        self.phase_ticks = 0
        self.raw_temp = 6.0
        self.raw_humidity = 55.0
        self.raw_tilt = 1.0
        self.raw_accel = 1.0
        self.temp_hist: deque[float] = deque(maxlen=5)  # 滤波窗口 N=5 滑动平均
        self.tilt_hist: deque[float] = deque(maxlen=5)
        for _ in range(5):
            self.temp_hist.append(self.raw_temp)
            self.tilt_hist.append(self.raw_tilt)

        # 设备输出状态
        self.lock_state = 0
        self.alarm_type = 0
        self.buzzer_on = 0
        self.buzzer_muted = False
        self.buzzer_test_until = 0.0
        self.boot_id = random.randint(1, 2147483647)
        self.state_version = 0
        self.manual_timeout_ms = manual_timeout_ms or 60000
        self.manual_led: Optional[int] = None
        self.manual_fan: Optional[int] = None
        self.manual_active = 0
        self.lease_deadline = 0.0
        self._lease_cmd_id = ""
        self.led_state = 0
        self.fan_state = 0
        self.music_state = 0
        self.music_track_id = ""
        self.music_volume = 0
        self.track_ids = tuple(track_ids)
        self.stream_available = stream_available
        self.prefetch_deadline = 0.0
        self._prefetch_expires = 0.0
        self._prefetch_cmd_id = ""
        self._recent: deque[tuple[str, float]] = deque(maxlen=8)
        self._wake = threading.Event()
        self.count = 0

    # ------------------------------------------------------------------ 控制
    def apply_control(self, payload: dict[str, Any]) -> dict[str, Any]:
        """按设备接收顺序交给管道；返回已应用属性与本次回执（非 HTTP 最终状态）。"""
        received = time.monotonic()
        cmd_id = payload.get("cmd_id") or uuid.uuid4().hex[:16]
        with self._lock:
            self._service_timers(time.monotonic())
            now = time.monotonic()
            result, reason = self._check_command(payload, cmd_id, received, now)
            applied = {}
            if result == 1:
                if self._prefetch_cmd_id and "cmd_music" in payload:
                    # 切歌、暂停或停止必须终结旧请求，防止旧定时器重新开始播放。
                    self.pipeline.ingest({"cmd_id": self._prefetch_cmd_id, "cmd_result": 2, "cmd_reason": 6})
                    self._prefetch_cmd_id = ""
                before = self._outputs()
                self._apply(payload, cmd_id, now)
                self._drive_outputs(now)
                if payload.get("cmd_music") == 1:
                    result = 0  # 只表示已受理；预缓冲完成后再提交该命令的最终版本。
                    self._prefetch_cmd_id = cmd_id
                    self.prefetch_deadline = now + 0.300
                    self._prefetch_expires = received + payload.get("cmd_ttl_ms", 10000) / 1000
                else:
                    self._bump_if_changed(before)
                applied = {k: v for k, v in payload.items() if k not in ("state_version", "cmd_ttl_ms")}
                self._wake.set()
            receipt = {"cmd_id": cmd_id, "cmd_result": result, "cmd_reason": reason}
            self._report(receipt)
            return {**applied, **receipt}

    def _check_command(self, payload: dict[str, Any], cmd_id: str, received: float, now: float) -> tuple[int, int]:
        if cmd_id == self._prefetch_cmd_id or any(key == cmd_id and now - at < 30 for key, at in self._recent):
            return 5, 0
        self._recent.append((cmd_id, now))
        has_peripheral = any(k in payload for k in PERIPHERAL_ACTIONS)
        if "cmd_music" in payload and has_peripheral:
            # 音乐控制与外设分单；否则同一命令可能在预缓冲期间产生租约超时。
            return 2, 2
        if not has_peripheral and "cmd_music" not in payload and "cmd_volume" not in payload:
            return 2, 1
        ttl = payload.get("cmd_ttl_ms", 10000)
        version = payload.get("state_version", 0)
        if not (1000 <= ttl <= 60000) or payload.get("cmd_lock_state", 0) not in (0, 2):
            return 2, 2
        # 锁内按当前生效的另一端复核，避免并发单边调整穿透 HTTP 校验。
        low = payload.get("temp_min", self.temp_min)
        high = payload.get("temp_max", self.temp_max)
        tilt = payload.get("tilt_max", self.tilt_max)
        if not all(type(v) in (int, float) for v in (low, high, tilt)):
            return 2, 2
        if not (-40 <= low < high <= 125 and 5 <= tilt <= 90):
            return 2, 2
        if (now - received) * 1000 > ttl:
            return 3, 4
        if version and version != self.state_version:
            return 2, 3
        if self.lock_state == 1 and ("cmd_led" in payload or "cmd_fan" in payload):
            return 2, 5
        music = payload.get("cmd_music")
        track = payload.get("cmd_track_id")
        if music not in (None, 0, 1, 2, 3):
            return 2, 2
        if music == 1 and (not track or track not in self.track_ids):
            return 2, 7
        if music == 3 and (not self.track_ids or (track is not None and track not in self.track_ids)):
            return 2, 7
        if music in (1, 3) and not self.stream_available:
            return 2, 8
        return 1, 0

    def _apply(self, payload: dict[str, Any], cmd_id: str, now: float) -> None:
        for key in ("temp_max", "temp_min", "tilt_max"):
            if key in payload:
                setattr(self, key, float(payload[key]))
        if "cmd_lock_state" in payload:
            self.lock_state = int(payload["cmd_lock_state"])
            self.alarm_type = 0
            self.buzzer_muted = False
            self.buzzer_test_until = 0.0
            self.phase = "unlocked" if self.lock_state == 2 else "normal"
            self.phase_ticks = 0
        if "cmd_buzzer" in payload:
            self.buzzer_muted = payload["cmd_buzzer"] == 0
            self.buzzer_test_until = 0.0 if self.buzzer_muted else now + 0.300
        if "cmd_led" in payload or "cmd_fan" in payload:
            self.manual_led = payload.get("cmd_led", self.manual_led)
            self.manual_fan = payload.get("cmd_fan", self.manual_fan)
            self.manual_active = 1
            self.lease_deadline = now + (payload.get("manual_timeout_ms") or self.manual_timeout_ms) / 1000
            self._lease_cmd_id = cmd_id
        self.music_volume = payload.get("cmd_volume", self.music_volume)
        action = payload.get("cmd_music")
        if action == 0:
            self.music_state, self.music_track_id = 0, ""
        elif action == 1:
            self.music_state, self.music_track_id = 3, payload["cmd_track_id"]
        elif action == 2:
            self.music_state = 2
        elif action == 3:
            track = payload.get("cmd_track_id")
            if track is None:
                index = self.track_ids.index(self.music_track_id) + 1 if self.music_track_id in self.track_ids else 0
                track = self.track_ids[index % len(self.track_ids)]
            self.music_state, self.music_track_id = 1, track

    def _outputs(self) -> tuple[Any, ...]:
        return (self.lock_state, self.alarm_type, self.buzzer_on, self.buzzer_muted, self.buzzer_test_until,
                self.temp_min, self.temp_max, self.tilt_max, self.led_state, self.fan_state,
                self.manual_active, self.lease_deadline, self.music_state, self.music_track_id, self.music_volume)

    def _bump_if_changed(self, before: tuple[Any, ...]) -> bool:
        if self._outputs() == before:
            return False
        self.state_version = (self.state_version + 1) & 0x7fffffff
        return True

    def _drive_outputs(self, now: float) -> Optional[dict[str, Any]]:
        alarm = self.lock_state == 1
        receipt = None
        if self.manual_active and (alarm or now >= self.lease_deadline):
            receipt = {"cmd_id": self._lease_cmd_id, "cmd_result": 4, "cmd_reason": 5 if alarm else 0}
            self.manual_active = 0
            self.manual_led = self.manual_fan = None
            self.lease_deadline = 0.0
            self._lease_cmd_id = ""
        # 报警声光按逻辑开关上报，不在 250ms 闪烁沿反复增加状态版本。
        self.led_state = self.manual_led if self.manual_led is not None else int(self.lock_state != 0)
        self.fan_state = self.manual_fan or 0
        if now >= self.buzzer_test_until:
            self.buzzer_test_until = 0.0
        self.buzzer_on = int((alarm and not self.buzzer_muted) or self.buzzer_test_until > now)
        return receipt

    def _tick_outputs(self, now: float, before: tuple[Any, ...]) -> Optional[dict[str, Any]]:
        receipt = self._drive_outputs(now)
        self._bump_if_changed(before)
        if not self._prefetch_cmd_id or now < self.prefetch_deadline:
            return receipt
        if receipt:
            self._report(receipt)  # 同一时刻租约到期和预缓冲完成，两条回执都要送达
        cmd_id, self._prefetch_cmd_id = self._prefetch_cmd_id, ""
        before = self._outputs()
        if now > self._prefetch_expires:
            result, reason = 3, 4
        elif not self.stream_available:
            result, reason = 2, 8
        else:
            result, reason = 1, 0
        self.music_state = 1 if result == 1 else 0
        if not self.music_state:
            self.music_track_id = ""
        self._bump_if_changed(before)
        return {"cmd_id": cmd_id, "cmd_result": result, "cmd_reason": reason}

    def _service_timers(self, now: float) -> None:
        """租约、短鸣与预缓冲采用单调时钟，不依赖遥测节拍。"""
        before = self._outputs()
        receipt = self._tick_outputs(now, before)
        if receipt or self._outputs() != before:
            self._report(receipt)

    def stop(self) -> None:
        self._stop_event.set()
        self._wake.set()

    # ------------------------------------------------------------------ 循环
    def run(self) -> None:
        LOG.info("仿真器已启动：每 %.0fms 一条遥测（温度 %.1f~%.1f℃，倾角阈值 %.1f°）",
                 self.interval * 1000, self.temp_min, self.temp_max, self.tilt_max)
        next_at = time.monotonic()
        while not self._stop_event.is_set():
            self._wake.clear()
            try:
                if time.monotonic() >= next_at:
                    self.step()
                    next_at = max(time.monotonic(), next_at + self.interval)
                with self._lock:
                    self._service_timers(time.monotonic())
                    due = [next_at]
                    if self.manual_active:
                        due.append(self.lease_deadline)
                    if self.buzzer_test_until:
                        due.append(self.buzzer_test_until)
                    if self._prefetch_cmd_id:
                        due.append(self.prefetch_deadline)
                delay = max(0.0, min(due) - time.monotonic())
            except Exception:  # noqa: BLE001
                LOG.exception("仿真器生成遥测失败")
                delay = self.interval
            if not self._stop_event.is_set():
                self._wake.wait(delay)
        LOG.info("仿真器已停止，共生成 %d 条遥测", self.count)

    # ------------------------------------------------------------------ 单步
    def step(self) -> None:
        with self._lock:
            self.tick += 1
            self.phase_ticks += 1
            before = self._outputs()
            self._advance_physics()
            self._advance_alarm_logic()
            receipt = self._tick_outputs(time.monotonic(), before)
            row = self._report(receipt, sampled=True)
        self.count += 1
        if self.count == 1 or self.count % 40 == 0:
            LOG.info("仿真遥测 #%d: T=%.2f(滤波 %.2f) H=%.1f tilt=%.1f accel=%.2f lock=%d alarm=%d buzz=%d",
                     row["id"], row["temp_raw"] or 0, row["temp_filtered"] or 0,
                     row["humidity"] or 0, row["tilt_angle"] or 0, row["accel_g"] or 0,
                     row["lock_state"], row["alarm_type"], row["buzzer_on"])

    def _report(self, receipt: Optional[dict[str, Any]] = None, *, sampled: bool = False) -> dict[str, Any]:
        # 由持锁的设备线程或控制线程串行提交，避免旧快照落在新回执之后。
        params: dict[str, Any] = {
            "lock_state": self.lock_state, "alarm_type": self.alarm_type, "buzzer_on": self.buzzer_on,
            "boot_id": self.boot_id, "state_version": self.state_version,
            "led_state": self.led_state, "fan_state": self.fan_state, "manual_active": self.manual_active,
            "music_state": self.music_state, "music_track_id": self.music_track_id, "music_volume": self.music_volume,
            "cmd_id": "", "cmd_result": 0, "cmd_reason": 0,
        }
        if sampled:
            params.update({
                "temp_raw": round(self.raw_temp, 2),
                "temp_filtered": round(sum(self.temp_hist) / len(self.temp_hist), 2),
                "humidity": round(self.raw_humidity, 2),
                "tilt_angle": round(sum(self.tilt_hist) / len(self.tilt_hist), 2),
                "accel_g": round(self.raw_accel, 3),
            })
        if receipt:
            params.update(receipt)
        row, _alarms = self.pipeline.ingest(params, utc_now_iso())
        return row

    def _advance_physics(self) -> None:
        rnd = random.uniform
        if self.phase == "normal":
            base = 6.0 + 1.6 * math.sin(self.tick / 40.0)
            self.raw_temp += max(-0.25, min(0.25, (base - self.raw_temp) * 0.2)) + rnd(-0.06, 0.06)
            self.raw_humidity += max(-0.6, min(0.6, (55.0 - self.raw_humidity) * 0.1)) + rnd(-0.3, 0.3)
            self.raw_tilt += (1.0 - self.raw_tilt) * 0.3 + rnd(-0.15, 0.15)
            self.raw_accel = 1.0 + rnd(-0.02, 0.02)
            if self.phase_ticks >= 24:
                kind = self.cycle % 3
                self.phase = ("overheat", "tilt", "impact")[kind]
                self.phase_ticks = 0
        elif self.phase == "overheat":
            target = self.temp_max + 3.0
            self.raw_temp = min(target, self.raw_temp + 1.6) + rnd(-0.05, 0.05)
            self.raw_humidity = min(75.0, self.raw_humidity + 0.5)
            self.raw_tilt += (1.5 - self.raw_tilt) * 0.3
            self.raw_accel = 1.0 + rnd(-0.02, 0.02)
        elif self.phase == "tilt":
            self.raw_tilt = min(self.tilt_max + 15.0, self.raw_tilt + 6.0)
            self.raw_temp += (8.0 - self.raw_temp) * 0.1
            self.raw_humidity = min(70.0, self.raw_humidity + 0.2)
            self.raw_accel = 1.0 + rnd(-0.02, 0.02)
        elif self.phase == "impact":
            if self.phase_ticks <= 2:
                self.raw_accel = 2.8 + rnd(0.0, 0.5)
            else:
                self.raw_accel = 1.0 + rnd(-0.03, 0.03)
            self.raw_temp += (8.0 - self.raw_temp) * 0.1
            self.raw_tilt += (1.5 - self.raw_tilt) * 0.3
        elif self.phase == "cool":
            cool_target = max(self.temp_min + 3.0, 5.0)
            self.raw_temp = max(cool_target, self.raw_temp - 1.8) + rnd(-0.05, 0.05)
            self.raw_tilt = max(1.0, self.raw_tilt - 8.0) + rnd(-0.1, 0.1)
            self.raw_humidity += max(-0.8, min(0.8, (55.0 - self.raw_humidity) * 0.15))
            self.raw_accel = 1.0 + rnd(-0.02, 0.02)
        elif self.phase == "unlocked":
            self.raw_temp += max(-0.3, min(0.3, (6.0 - self.raw_temp) * 0.2))
            self.raw_tilt += (1.0 - self.raw_tilt) * 0.3
            self.raw_humidity += max(-0.6, min(0.6, (55.0 - self.raw_humidity) * 0.1))
            self.raw_accel = 1.0 + rnd(-0.02, 0.02)

        self.raw_temp = max(self.temp_min - 3.0, min(45.0, self.raw_temp))
        self.raw_humidity = max(20.0, min(95.0, self.raw_humidity))
        self.raw_tilt = max(0.0, min(90.0, self.raw_tilt))
        self.temp_hist.append(self.raw_temp)
        self.tilt_hist.append(self.raw_tilt)

    def _raise_alarm(self, alarm_type: int) -> None:
        if self.lock_state != 1 or self.alarm_type != alarm_type:
            self.lock_state = 1
            self.alarm_type = alarm_type
            self.buzzer_muted = False  # 新报警重新开启蜂鸣器

    def _advance_alarm_logic(self) -> None:
        temp_f = sum(self.temp_hist) / len(self.temp_hist)
        tilt_f = sum(self.tilt_hist) / len(self.tilt_hist)

        if self.phase == "overheat":
            if temp_f > self.temp_max or temp_f < self.temp_min:
                self._raise_alarm(1)
                if self.phase_ticks >= 10:
                    self.phase = "cool"
                    self.phase_ticks = 0
        elif self.phase == "tilt":
            if tilt_f > self.tilt_max:
                self._raise_alarm(3)
                if self.phase_ticks >= 8:
                    self.phase = "cool"
                    self.phase_ticks = 0
        elif self.phase == "impact":
            if self.raw_accel > 2.2 or self.raw_accel < 0.3:
                self._raise_alarm(4)
            if self.phase_ticks >= 4:
                self.phase = "cool"
                self.phase_ticks = 0
        elif self.phase == "cool":
            recovered = False
            if self.lock_state == 1 and self.alarm_type == 1:
                recovered = temp_f < self.temp_max - 1.5 and temp_f > self.temp_min
            elif self.lock_state == 1 and self.alarm_type == 3:
                recovered = tilt_f < self.tilt_max - 5.0
            elif self.lock_state == 1 and self.alarm_type == 4:
                recovered = self.phase_ticks >= 3
            elif self.lock_state != 1:
                recovered = True
            if recovered:
                # 模拟现场人员 NFC 签收解锁
                self.lock_state = 2
                self.alarm_type = 0
                self.buzzer_on = 0
                self.buzzer_muted = False
                self.phase = "unlocked"
                self.phase_ticks = 0
        elif self.phase == "unlocked":
            if self.phase_ticks >= 6:
                # 签收后重新布防
                self.lock_state = 0
                self.alarm_type = 0
                self.phase = "normal"
                self.phase_ticks = 0
                self.cycle += 1


if __name__ == "__main__":  # 自测：直接跑若干步并打印（不依赖 FastAPI）
    import json as _json

    class _NullBroadcaster:
        def publish(self, frame: dict) -> None:
            if frame.get("type") == "alarm":
                print("ALARM:", _json.dumps(frame["data"], ensure_ascii=False))

    from db import Database  # type: ignore
    from pipeline import Broadcaster, Pipeline  # type: ignore

    sim_pipe = Pipeline(Database(), Broadcaster())
    sim = Simulator(sim_pipe)
    for _ in range(140):
        sim.step()
    print("sim done, rows =", sim_pipe.db.count_telemetry())
