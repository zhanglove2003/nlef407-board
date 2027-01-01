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
from collections import deque
from typing import Any, Optional

from db import utc_now_iso

LOG = logging.getLogger("coldchain.simulator")


class Simulator(threading.Thread):
    def __init__(
        self,
        pipeline: Any,
        interval: float = 0.5,
        temp_min: float = 2.0,
        temp_max: float = 30.0,
        tilt_max: float = 35.0,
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
        self.buzzer_test_until = -1
        self.count = 0

    # ------------------------------------------------------------------ 控制
    def apply_control(self, payload: dict[str, Any]) -> dict[str, Any]:
        """把 /api/control 的下发属性作用到仿真设备状态，返回实际应用后的字段。"""
        applied: dict[str, Any] = {}
        with self._lock:
            if "temp_max" in payload:
                self.temp_max = float(payload["temp_max"])
                applied["temp_max"] = self.temp_max
            if "temp_min" in payload:
                self.temp_min = float(payload["temp_min"])
                applied["temp_min"] = self.temp_min
            if "tilt_max" in payload:
                self.tilt_max = float(payload["tilt_max"])
                applied["tilt_max"] = self.tilt_max
            if "cmd_buzzer" in payload:
                b = int(payload["cmd_buzzer"])
                applied["cmd_buzzer"] = b
                if b == 1:
                    self.buzzer_test_until = self.tick + 6
                    self.buzzer_muted = False
                    self.buzzer_on = 1
                else:
                    self.buzzer_muted = True
                    self.buzzer_on = 0
            if "cmd_lock_state" in payload:
                ls = int(payload["cmd_lock_state"])
                applied["cmd_lock_state"] = ls
                self.lock_state = ls
                self.alarm_type = 0
                self.buzzer_on = 0
                self.buzzer_muted = False
                if ls == 2:
                    self.phase = "unlocked"
                    self.phase_ticks = 0
                else:
                    self.phase = "normal"
                    self.phase_ticks = 0
        return applied

    def stop(self) -> None:
        self._stop_event.set()

    # ------------------------------------------------------------------ 循环
    def run(self) -> None:
        LOG.info("仿真器已启动：每 %.0fms 一条遥测（温度 %.1f~%.1f℃，倾角阈值 %.1f°）",
                 self.interval * 1000, self.temp_min, self.temp_max, self.tilt_max)
        next_at = time.monotonic()
        while not self._stop_event.is_set():
            try:
                self.step()
            except Exception:  # noqa: BLE001
                LOG.exception("仿真器生成遥测失败")
            next_at += self.interval
            delay = next_at - time.monotonic()
            if delay < 0:
                next_at = time.monotonic()
                delay = 0
            if self._stop_event.wait(delay):
                break
        LOG.info("仿真器已停止，共生成 %d 条遥测", self.count)

    # ------------------------------------------------------------------ 单步
    def step(self) -> None:
        with self._lock:
            self.tick += 1
            self.phase_ticks += 1
            self._advance_physics()
            self._advance_alarm_logic()

            temp_filtered = sum(self.temp_hist) / len(self.temp_hist)
            tilt_filtered = sum(self.tilt_hist) / len(self.tilt_hist)
            params = {
                "temp_raw": round(self.raw_temp, 2),
                "temp_filtered": round(temp_filtered, 2),
                "humidity": round(self.raw_humidity, 2),
                "tilt_angle": round(tilt_filtered, 2),
                "accel_g": round(self.raw_accel, 3),
                "lock_state": self.lock_state,
                "alarm_type": self.alarm_type,
                "buzzer_on": self.buzzer_on,
            }
            ts = utc_now_iso()
        row, _alarms = self.pipeline.ingest(params, ts)
        self.count += 1
        if self.count == 1 or self.count % 40 == 0:
            LOG.info("仿真遥测 #%d: T=%.2f(滤波 %.2f) H=%.1f tilt=%.1f accel=%.2f lock=%d alarm=%d buzz=%d",
                     row["id"], row["temp_raw"] or 0, row["temp_filtered"] or 0,
                     row["humidity"] or 0, row["tilt_angle"] or 0, row["accel_g"] or 0,
                     row["lock_state"], row["alarm_type"], row["buzzer_on"])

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

        # 蜂鸣器输出：报警时鸣叫（可被远程消音），或远程测试鸣叫期间
        if self.lock_state == 1 and not self.buzzer_muted:
            self.buzzer_on = 1
        elif self.tick <= self.buzzer_test_until:
            self.buzzer_on = 1
        else:
            self.buzzer_on = 0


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