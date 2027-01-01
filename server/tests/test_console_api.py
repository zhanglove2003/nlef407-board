"""In-process ASGI checks: no socket, cloud credentials, httpx or persistent database."""
from __future__ import annotations

import asyncio
import json
import os
import sqlite3
import sys
import tempfile
import unittest
import uuid
import wave
from pathlib import Path
from unittest.mock import patch

SERVER = Path(__file__).resolve().parents[1]
if str(SERVER) not in sys.path:
    sys.path.append(str(SERVER))

import aliyun_iot  # noqa: E402

# main initializes its database at import. Isolate that too, before any lifespan startup.
_temp = tempfile.TemporaryDirectory()
unittest.addModuleCleanup(_temp.cleanup)
_web = Path(_temp.name) / "web"
_web.mkdir()
(_web / "index.html").write_text("<p>test</p>", encoding="utf-8")
with patch.object(aliyun_iot, "load_config", return_value={}), patch.dict(os.environ, {
    "SIMULATOR": "1", "DB_PATH": str(Path(_temp.name) / "startup.db"),
    "CONSOLE_TOKEN": "", "COMMAND_TTL_MS": "10000", "MANUAL_TIMEOUT_MS": "60000",
    "MEDIA_DIR": str(SERVER / "media"), "WEB_DIR": str(_web),
}):
    import main


async def http(path, data=None, *, token=None, ip="127.0.0.1"):
    path, _, query = path.partition("?")
    headers = [(b"content-type", b"application/json")]
    if token is not None:
        headers.append((b"x-console-token", token.encode()))
    scope = {
        "type": "http", "asgi": {"version": "3.0", "spec_version": "2.4"},
        "http_version": "1.1", "scheme": "http", "path": path, "query_string": query.encode(),
        "method": "POST" if data is not None else "GET", "headers": headers,
        "client": (ip, 12345), "server": ("test", 80),
    }
    packets = []
    request = {"type": "http.request", "body": json.dumps(data).encode() if data is not None else b""}

    async def receive():
        nonlocal request
        if request is None:
            await asyncio.Event().wait()  # old Starlette listens for disconnect while streaming
        packet, request = request, None
        return packet

    async def send(packet):
        packets.append(packet)

    await main.app(scope, receive, send)
    head, *chunks = packets
    headers = {k.decode(): v.decode() for k, v in head["headers"]}
    body = b"".join(chunk["body"] for chunk in chunks)
    if headers.get("content-type", "").startswith("application/json"):
        body = json.loads(body)
    return head["status"], body, headers


class ConsoleAPI(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.db = main.db_mod.Database(self.root / "test.db")
        bus = main.Broadcaster()
        self.pipe = main.Pipeline(self.db, bus)
        self.sim = main.Simulator(self.pipe, track_ids=main._track_ids(),
                                  stream_available=main.audio_stream is not None)
        runtime = {"simulator": True, "sim": self.sim, "amqp_connected": False}
        settings = patch.multiple(main, DATABASE=self.db, PIPELINE=self.pipe, BROADCASTER=bus,
                                  RUNTIME=runtime, CONFIG={}, FORCE_SIMULATOR=True, CONSOLE_TOKEN="",
                                  _rate_counts={}, _window_end=0.0, RATE_LIMIT_MAX=60, RATE_LIMIT_WINDOW_S=10)
        settings.start()
        self.addCleanup(settings.stop)

    async def test_simulator_lifespan_and_static_mount(self):
        async with main.lifespan(main.app):
            sim = main.RUNTIME["sim"]
            self.assertTrue(sim.is_alive())
            self.assertEqual((await http("/"))[:2], (200, b"<p>test</p>"))
            self.assertEqual((await http("/console?d=unit-1"))[:2], (200, b"<p>test</p>"))
            self.assertEqual((await http("/api/commands"))[:2], (200, {"commands": []}))
            with patch.object(aliyun_iot, "openapi_configured", return_value=True), patch.object(
                aliyun_iot, "set_device_property"
            ) as send:
                _, body, _ = await http("/api/control", {"cmd_buzzer": 0})
                self.assertTrue(body["cloud"]["simulated"])
                send.assert_not_called()
        self.assertFalse(sim.is_alive())

    async def test_health_legacy_control_and_history(self):
        code, health, _ = await http("/api/health")
        self.assertEqual(code, 200)
        self.assertEqual(health, {"ok": True, "amqp_connected": False, "simulator": True,
                                  "db_rows": 0, "last_ts": None})
        old = {"cmd_lock_state": 2, "cmd_buzzer": 0, "temp_max": 25.5, "temp_min": 2, "tilt_max": 5}
        code, data, _ = await http("/api/control", old)
        self.assertEqual(code, 200)
        self.assertTrue(data["ok"] and data["cloud"]["simulated"])
        self.assertLessEqual(old.items(), data["sent"].items())
        self.assertEqual(data["sent"]["cmd_ttl_ms"], 10000)
        self.assertEqual(data["sent"]["state_version"], 0)
        self.assertEqual(data["status"], "pending")
        self.assertRegex(data["cmd_id"], r"^[0-9a-f]{16}$")
        self.assertEqual(str(uuid.UUID(data["request_id"])), data["request_id"])
        self.assertTrue(data["detail"])
        self.sim.step()
        _, history, _ = await http("/api/history?limit=1")
        self.assertEqual(set(history["items"][0]), set(main.db_mod.TELEMETRY_COLUMNS))
        _, alarms, _ = await http("/api/alarms")
        self.assertEqual({a["kind"] for a in alarms["items"]}, {"remote_unlock", "control"})

    async def test_control_validation(self):
        invalid = [
            {}, {"cmd_id": "only"}, {"cmd_track_id": "only"}, {"manual_timeout_ms": 10},
            {"cmd_fan": True}, {"cmd_led": 2}, {"cmd_lock_state": 1}, {"cmd_buzzer": -1},
            {"cmd_music": 1}, {"cmd_music": 4}, {"cmd_music": 1, "cmd_track_id": "bad/path"},
            {"cmd_volume": -1}, {"cmd_volume": 101}, {"cmd_volume": "10"},
            {"temp_min": 5, "temp_max": 4}, {"tilt_max": 4.99}, {"tilt_max": 90.1},
        ]
        for key, value in (("cmd_id", ""), ("cmd_id", "a" * 33), ("cmd_id", "invalid!"),
                           ("cmd_ttl_ms", 999), ("cmd_ttl_ms", 60001), ("state_version", 2**31),
                           ("manual_timeout_ms", 600001), ("unknown", 1)):
            invalid.append({"cmd_led": 1, key: value})
        invalid.append({"cmd_music": 1, "cmd_track_id": "absent_track"})
        for item in invalid:
            with self.subTest(item=item):
                code, body, _ = await http("/api/control", item)
                self.assertEqual(code, 400)
                self.assertFalse(body["ok"])
                self.assertTrue(body["detail"] and body["error"])
                self.assertEqual(body["sent"], {})
                self.assertIsNone(body["cloud"])
        self.assertEqual(self.db.list_commands(), [])
        self.assertEqual(len(self.db.list_audit()), len(invalid))

    async def test_music_and_peripherals_must_be_separate(self):
        controls = {"cmd_led": 0, "cmd_fan": 1, "cmd_lock_state": 2, "cmd_buzzer": 0,
                    "temp_max": 27, "temp_min": 0, "tilt_max": 60}
        for action in range(4):
            for key, value in controls.items():
                with self.subTest(action=action, control=key):
                    payload = {"cmd_music": action, "cmd_track_id": "test", "cmd_volume": 0, key: value}
                    code, body, _ = await http("/api/control", payload)
                    self.assertEqual(code, 400)
                    self.assertIn("播放命令须与其他外设控制分单", body["detail"])
                    self.assertEqual(body["sent"], {})
        self.assertEqual(self.db.list_commands(), [])
        self.assertFalse(self.sim.manual_active or self.sim.music_state)
        with patch.object(main, "_track_ids", return_value=["test"]), patch.object(
            main, "FORCE_SIMULATOR", False
        ), patch.object(aliyun_iot, "openapi_configured", return_value=True), patch.object(
            aliyun_iot, "set_device_property", return_value={"ok": True}
        ) as send:
            for action in range(4):
                payload = {"cmd_music": action, "cmd_track_id": "test", "cmd_volume": 40,
                           "cmd_id": f"music-{action}", "cmd_ttl_ms": 5000, "state_version": 0,
                           "manual_timeout_ms": 100}
                code, body, _ = await http("/api/control", payload)
                self.assertEqual((code, body["status"]), (200, "pending"))
            self.assertEqual(send.call_count, 4)

    async def test_single_threshold_against_current_limit(self):
        for invalid in ({"temp_min": 31}, {"temp_min": 30}, {"temp_max": 2}):
            code, body, _ = await http("/api/control", invalid)
            self.assertEqual(code, 400)
            self.assertFalse(body["ok"])
            self.assertEqual(body["sent"], {})
            self.assertIn("temp_min", body["error"])
        self.assertEqual(self.db.list_commands(), [])
        _, changed, _ = await http("/api/control", {"temp_max": 9.5})
        self.assertTrue(changed["ok"])
        self.assertNotIn("temp_min", changed["sent"])
        self.assertEqual((await http("/api/control", {"temp_min": 10}))[0], 400)
        self.assertEqual((self.sim.temp_min, self.sim.temp_max), (2, 9.5))

    async def test_cloud_threshold_unknown_then_reported(self):
        with patch.object(main, "FORCE_SIMULATOR", False), patch.object(
            aliyun_iot, "openapi_configured", return_value=True
        ), patch.object(aliyun_iot, "set_device_property", return_value={"ok": True}) as send:
            # 仿真器可提供演示遥测，但不能用其 30 ℃ 上限拒绝真实设备的命令。
            self.sim.apply_control({"cmd_buzzer": 0})
            for item in ({"temp_min": 125}, {"temp_max": -40}):
                self.assertEqual((await http("/api/control", item))[0], 400)
            send.assert_not_called()
            self.assertEqual((await http("/api/control", {"temp_min": 35}))[0], 200)
            main.RUNTIME["sim"] = None
            self.pipe.ingest({"temp_filtered": 4, "temp_max": 20})
            self.assertEqual((await http("/api/control", {"temp_min": 21}))[0], 400)
            self.assertEqual(send.call_count, 1)

    async def test_command_queries_and_duplicate(self):
        payload = {"cmd_fan": 1, "cmd_id": "fan-1_A", "manual_timeout_ms": 0, "cmd_ttl_ms": 1000}
        code, result, _ = await http("/api/control", payload)
        self.assertEqual((code, result["status"], result["cmd_id"]), (200, "pending", "fan-1_A"))
        self.assertEqual(result["sent"]["manual_timeout_ms"], 60000)
        _, row, _ = await http("/api/commands/fan-1_A")
        self.assertEqual(row["payload"], result["sent"])
        self.assertEqual(row["request_id"], result["request_id"])
        self.assertEqual(row["status"], "applied")
        self.assertGreaterEqual(row["updated_ts"], row["created_ts"])
        _, retry, _ = await http("/api/control", {"cmd_fan": 0, "cmd_id": "fan-1_A"})
        self.assertNotEqual(result["request_id"], retry["request_id"])
        self.assertEqual(retry["cloud"]["applied"]["cmd_result"], 5)
        self.assertEqual(self.sim.fan_state, 1)
        self.assertEqual((await http("/api/commands?limit=1"))[1]["commands"], [row])
        self.assertEqual((await http("/api/commands/missing"))[0], 404)
        for limit in (0, 501):
            self.assertEqual((await http(f"/api/commands?limit={limit}"))[0], 400)

    async def test_manual_timeout_and_alarm_rejection(self):
        await http("/api/control", {"cmd_led": 1, "cmd_id": "lamp"})
        self.assertEqual(self.db.get_command("lamp")["status"], "applied")
        self.sim.lease_deadline = 0
        self.sim.step()
        self.assertEqual(self.db.get_command("lamp")["status"], "timeout")
        self.assertEqual(self.pipe.last["cmd_result"], 4)
        self.assertFalse(self.sim.led_state or self.sim.manual_active)
        await http("/api/control", {"cmd_fan": 1, "cmd_id": "fan"})
        self.sim.lock_state, self.sim.alarm_type = 1, 1
        self.sim.step()
        preempted = self.db.get_command("fan")
        self.assertEqual((preempted["status"], preempted["reason"]), ("timeout", 5))
        self.assertFalse(self.sim.fan_state or self.sim.manual_active)
        _, rejected, _ = await http("/api/control", {"cmd_led": 0})
        self.assertFalse(rejected["ok"])
        self.assertEqual((rejected["status"], rejected["reason"]), ("rejected", 5))
        self.assertEqual(self.db.get_command(rejected["cmd_id"])["reason"], 5)

    async def test_simulator_queued_command_expires(self):
        # 仅替换模拟器的时钟：在获取设备锁时已经过了 1001 ms。
        with patch("simulator.time") as clock:
            clock.monotonic.side_effect = (10.0, 11.001, 11.001)
            code, body, _ = await http("/api/control", {"cmd_buzzer": 1, "cmd_ttl_ms": 1000})
        self.assertEqual((code, body["ok"], body["status"]), (200, False, "expired"))
        self.assertEqual(body["reason"], 4)
        self.assertIn("过期", body["detail"])
        self.assertEqual(body["cloud"]["applied"]["cmd_result"], 3)
        row = self.db.get_command(body["cmd_id"])
        self.assertEqual((row["status"], row["reason"]), ("expired", 4))
        self.assertFalse(self.sim.buzzer_on)
        self.assertEqual(self.db.query_alarms(), [])
        self.assertEqual(self.db.list_audit()[0]["result"], "expired")

    async def test_websocket_snapshot_ping_and_receipts(self):
        await http("/api/control", {"cmd_id": "initial", "cmd_volume": 20})
        incoming, outgoing = asyncio.Queue(), asyncio.Queue()
        main.BROADCASTER.bind_loop(asyncio.get_running_loop())
        scope = {"type": "websocket", "path": "/ws/realtime", "scheme": "ws",
                 "headers": [], "query_string": b"", "subprotocols": []}
        task = asyncio.create_task(main.app(scope, incoming.get, outgoing.put))

        async def packet():
            return await asyncio.wait_for(outgoing.get(), 3)

        async def frame():
            return json.loads((await packet())["text"])

        try:
            await incoming.put({"type": "websocket.connect"})
            self.assertEqual((await packet())["type"], "websocket.accept")
            snapshot = await frame()
            self.assertEqual(snapshot["type"], "snapshot")
            self.assertEqual(snapshot["data"]["commands"][0]["cmd_id"], "initial")
            self.assertEqual(snapshot["data"]["music"]["volume"], 20)
            self.assertEqual(snapshot["data"]["telemetry"]["boot_id"], self.sim.boot_id)
            self.assertIn("alarms", snapshot["data"])
            for text in ("unknown", "ping"):
                await incoming.put({"type": "websocket.receive", "text": text})
            self.assertEqual((await frame())["type"], "pong")
            _, resp, _ = await http("/api/control", {"cmd_led": 1, "cmd_volume": 35})
            frames = [await frame() for _ in range(3)]
            frames = {f["type"]: f for f in frames}
            self.assertEqual(frames["music"]["music"]["volume"], 35)
            self.assertEqual(frames["telemetry"]["data"]["led_state"], 1)
            cmd = frames["command"]["cmd"]
            self.assertEqual((cmd["status"], cmd["result"], cmd["reason"]), ("applied", 1, 0))
            self.assertEqual(cmd["cmd_id"], resp["cmd_id"])
            self.assertEqual(cmd["request_id"], resp["request_id"])
            self.assertEqual(self.db.get_command(cmd["cmd_id"])["status"], "applied")
        finally:
            await incoming.put({"type": "websocket.disconnect", "code": 1000})
            await asyncio.wait_for(task, 3)

    async def test_device_receipt_before_cloud_error(self):
        self.pipe.ingest({"lock_state": 0})
        with patch.object(main, "FORCE_SIMULATOR", False), patch.object(
            aliyun_iot, "openapi_configured", return_value=True
        ), patch.object(aliyun_iot, "set_device_property") as send, patch.object(
            main.BROADCASTER, "publish"
        ) as publish:
            for result, expected in enumerate(("accepted", "applied", "rejected", "expired", "timeout")):
                reason = 2 if result == 2 else 0

                def receive_then_fail(_config, sent):
                    receipt = {"cmd_id": sent["cmd_id"], "cmd_result": result, "cmd_reason": reason}
                    if result == 1:
                        self.pipe.ingest({**receipt, "lock_state": 2})
                        raise TimeoutError("cloud timeout")
                    self.pipe.ingest(receipt)
                    return {"ok": False, "cloud": None, "error": "offline"}

                send.side_effect = receive_then_fail
                cmd_id = f"race-{result}"
                action = {"cmd_lock_state": 2} if result == 1 else {"cmd_fan": 1}
                code, body, _ = await http("/api/control", {**action, "cmd_id": cmd_id})
                self.assertEqual(code, 200)
                self.assertFalse(body["ok"])
                self.assertTrue(body["error"])
                self.assertEqual((body["status"], body["reason"]), (expected, reason))
                self.assertEqual(body["detail"], f"云端下发失败，但设备已回执：{expected}")
                self.assertEqual(self.db.get_command(cmd_id)["status"], expected)
                if result == 0:
                    self.pipe.ingest({"cmd_id": cmd_id, "cmd_result": 1})
                    self.assertEqual(self.db.get_command(cmd_id)["status"], "applied")
            self.assertNotIn("failed", [c.args[0].get("cmd", {}).get("status") for c in publish.call_args_list])
            self.assertEqual(self.pipe.last["lock_state"], 2)
            self.assertNotIn("nfc_unlock", [a["kind"] for a in self.db.query_alarms()])

    async def test_cloud_dispatch_requires_real_receipt(self):
        # Even with AMQP in fallback mode, a cloud send must not get a fabricated applied.
        with patch.object(main, "FORCE_SIMULATOR", False), patch.object(
            aliyun_iot, "openapi_configured", return_value=True
        ), patch.object(aliyun_iot, "set_device_property", return_value={"ok": True, "cloud": {}}) as send:
            _, data, _ = await http("/api/control", {"cmd_fan": 1, "cmd_id": "real"})
            send.assert_called_once_with({}, data["sent"])
            self.assertEqual(self.db.get_command("real")["status"], "pending")
            self.assertEqual(self.sim.fan_state, 0)
            self.pipe.ingest({"lock_state": 0})
            send.return_value = {"ok": False, "cloud": None, "error": "offline"}
            _, failure, _ = await http("/api/control", {"cmd_lock_state": 2})
            self.assertEqual(failure["error"], "offline")
            self.assertEqual(failure["status"], "failed")
            self.assertIsNone(failure["reason"])
            self.assertEqual(failure["detail"], "云端下发失败，设备未收到命令")
            _, failed, _ = await http("/api/commands/" + failure["cmd_id"])
            self.assertEqual(failed["status"], "failed")
            self.assertIsNone(failed["reason"])
            self.pipe.ingest({"cmd_id": failure["cmd_id"], "cmd_result": 1, "cmd_reason": 0, "lock_state": 2})
            self.assertEqual(self.pipe.last["lock_state"], 2)
            _, late, _ = await http("/api/commands/" + failure["cmd_id"])
            self.assertEqual((late["status"], late["reason"]), ("applied", 0))
            self.assertEqual(self.db.query_alarms(), [])
        consumer = aliyun_iot.AliyunAmqpConsumer({}, main._on_cloud_params)
        for result, status in ((0, "accepted"), (1, "applied"), (4, "timeout"), (5, "timeout")):
            consumer._handle_body(json.dumps({"items": {"cmd_id": {"value": "real"},
                                                       "cmd_result": {"value": result}}}))
            self.assertEqual(self.db.get_command("real")["status"], status)
        self.assertEqual(self.db.count_telemetry(), 0)

    def test_local_unlock_without_remote_command(self):
        self.pipe.ingest({"lock_state": 0})
        _, alarms = self.pipe.ingest({"lock_state": 2, "cmd_id": ""})
        self.assertEqual([a["kind"] for a in alarms], ["nfc_unlock"])
        _, alarms = self.pipe.ingest({"lock_state": 0})
        self.assertEqual([a["kind"] for a in alarms], ["rearm"])

    def test_remote_lock_attribution_after_restart(self):
        self.pipe.ingest({"temp_raw": 6, "lock_state": 0})
        sent = {"cmd_id": "open", "cmd_lock_state": 2}
        self.pipe.record_control(sent, log_actions=False)
        self.pipe.finish_control(sent, False)
        restored = main.Pipeline(main.db_mod.Database(self.db.path), main.Broadcaster())
        restored.restore()
        restored.record_control({"cmd_id": "other", "cmd_lock_state": 0}, log_actions=False)
        _, alarms = restored.ingest({"cmd_id": "open", "cmd_result": 1, "cmd_reason": 0, "lock_state": 2})
        self.assertNotIn("nfc_unlock", [a["kind"] for a in alarms])
        self.assertEqual(self.db.get_command("open")["status"], "applied")

    def test_unknown_and_split_unlock_receipts(self):
        self.pipe.ingest({"lock_state": 0})
        _, alarms = self.pipe.ingest({"cmd_id": "external", "cmd_result": 1, "lock_state": 2})
        self.assertNotIn("nfc_unlock", [a["kind"] for a in alarms])
        self.pipe.ingest({"lock_state": 0})
        sent = {"cmd_id": "split", "cmd_lock_state": 2}
        self.pipe.record_control(sent, log_actions=False)
        self.pipe.finish_control(sent, False)
        self.pipe.ingest({"cmd_id": "split", "cmd_result": 1, "cmd_reason": 0})
        _, alarms = self.pipe.ingest({"lock_state": 2})
        self.assertNotIn("nfc_unlock", [a["kind"] for a in alarms])
        self.pipe.ingest({"lock_state": 0})
        _, alarms = self.pipe.ingest({"lock_state": 2})
        self.assertEqual([a["kind"] for a in alarms], ["nfc_unlock"])

    def test_lock_transition_requires_matching_action(self):
        self.pipe.ingest({"lock_state": 0})
        self.pipe.record_control({"cmd_id": "unlock", "cmd_lock_state": 2}, log_actions=False)
        self.pipe.record_control({"cmd_id": "mute", "cmd_buzzer": 0}, log_actions=False)
        _, alarms = self.pipe.ingest({"cmd_id": "mute", "cmd_result": 1, "lock_state": 2})
        self.assertEqual([a["kind"] for a in alarms], ["nfc_unlock"])

    def test_command_status_advances_only(self):
        for status in ("applied", "rejected", "expired", "timeout", "duplicate"):
            original = self.db.upsert_command(status, "first", "unit", {"cmd_lock_state": 2}, status, 5, 1)
            for late in ("accepted", "pending", "failed", "duplicate", "rejected", "applied", "expired", "timeout"):
                if status == "applied" and late == "timeout":
                    continue
                with self.subTest(status=status, late=late):
                    self.assertEqual(self.db.update_command_status(status, late, 0, 2), original)
                    self.assertEqual(self.db.upsert_command(status, "retry", "other", {}, late, 0, 3), original)
        timed_out = self.db.update_command_status("applied", "timeout", 0, 4)
        self.assertEqual((timed_out["status"], timed_out["reason"], timed_out["updated_ts"]), ("timeout", 0, 4))

    def test_failed_and_accepted_are_nonterminal(self):
        with self.assertRaises(ValueError):
            self.db.update_command_status("id", "failed", None, 0)
        with self.assertRaises(ValueError):
            self.db.upsert_command("id", "first", "unit", {}, "unknown", 0, 0)
        self.db.upsert_command("id", "first", "unit", {"cmd_led": 1}, "pending", 0, 1)
        failed = self.db.update_command_status("id", "failed", 5, 2)
        self.assertEqual((failed["status"], failed["reason"]), ("failed", None))
        accepted = self.db.upsert_command("id", "retry", "other", {}, "accepted", 0, 3)
        self.assertEqual((accepted["status"], accepted["payload"], accepted["request_id"]),
                         ("accepted", {"cmd_led": 1}, "first"))
        self.assertEqual(self.db.update_command_status("id", "failed", None, 4), accepted)
        for result in (1, 0, 4, 1, 5):
            self.pipe.ingest({"cmd_id": "id", "cmd_result": result, "cmd_reason": 0})
        self.assertEqual(self.db.get_command("id")["status"], "timeout")
        self.assertEqual([r["result"] for r in reversed(self.db.list_audit())],
                         ["applied", "accepted", "timeout", "applied", "duplicate"])

    async def test_state_only_receipt_preserves_sample_time(self):
        sample_ts = "2026-01-01T00:00:00.000Z"
        self.pipe.ingest({"temp_filtered": 5, "humidity": 50}, sample_ts)
        self.pipe.ingest({"cmd_id": "lamp", "cmd_result": 1, "led_state": 1, "state_version": 2},
                         "2026-01-01T00:01:00.000Z")
        _, health, _ = await http("/api/health")
        self.assertEqual((health["db_rows"], health["last_ts"]), (1, sample_ts))
        self.assertEqual((self.pipe.last["ts"], self.pipe.last["led_state"]), (sample_ts, 1))

    async def test_optional_audio_module(self):
        (self.root / "test.json").write_text("{}", encoding="utf-8")
        (self.root / "other.wav").touch()
        with patch.multiple(main, audio_stream=None, MEDIA_DIR=self.root):
            self.assertEqual((await http("/api/music/stream/absent"))[0], 404)
            missing = {"cmd_music": 1, "cmd_track_id": "absent"}
            self.assertEqual((await http("/api/control", missing))[0], 400)
            self.assertEqual(self.db.list_commands(), [])
            for path in ("/api/music/tracks", "/api/music/stream/test", "/api/music/stream/other"):
                code, body, _ = await http(path)
                self.assertEqual(code, 503)
                self.assertFalse(body["ok"])
            async with main.lifespan(main.app):
                code, body, _ = await http("/api/control", {"cmd_music": 1, "cmd_track_id": "test"})
                self.assertEqual(code, 200)
                self.assertEqual(body["status"], "rejected")
                self.assertEqual(body["cloud"]["applied"]["cmd_reason"], 8)

    async def test_simulator_next_prefers_explicit_track(self):
        self.sim.track_ids = ("a", "b", "c")
        self.sim.stream_available = True
        _, body, _ = await http("/api/control", {"cmd_music": 3, "cmd_track_id": "b"})
        self.assertTrue(body["ok"])
        self.assertEqual((self.pipe.music["state"], self.pipe.music["track_id"]), (1, "b"))
        await http("/api/control", {"cmd_music": 3})
        self.assertEqual(self.pipe.music["track_id"], "c")
        _, missing, _ = await http("/api/control", {"cmd_music": 3, "cmd_track_id": "absent"})
        self.assertEqual((missing["status"], missing["reason"]), ("rejected", 7))
        self.assertEqual(self.pipe.music["track_id"], "c")
        self.sim.track_ids = ()
        _, empty, _ = await http("/api/control", {"cmd_music": 3})
        self.assertEqual((empty["status"], empty["reason"]), ("rejected", 7))

    @unittest.skipUnless(main.audio_stream, "audio_stream module unavailable")
    async def test_demo_tracks(self):
        if not any(main.MEDIA_DIR.glob("*.wav")):
            self.skipTest("no demo media")
        code, body, _ = await http("/api/music/tracks")
        self.assertEqual(code, 200)
        self.assertTrue(body["tracks"])
        track = body["tracks"][0]
        self.assertEqual(track["stream_path"], "/api/music/stream/" + track["id"])
        _, play, _ = await http("/api/control", {"cmd_music": 1, "cmd_track_id": track["id"]})
        self.assertTrue(play["ok"])
        self.assertEqual(self.pipe.music["track_id"], track["id"])
        self.assertEqual(self.db.get_command(play["cmd_id"])["status"], "accepted")
        self.assertEqual(self.pipe.music["state"], 3)
        self.sim.prefetch_deadline = 0
        self.sim.step()
        self.assertEqual(self.db.get_command(play["cmd_id"])["status"], "applied")
        self.assertEqual(self.pipe.music["state"], 1)

    @unittest.skipUnless(main.audio_stream, "audio_stream module unavailable")
    async def test_stream_headers_and_magic(self):
        with wave.open(str(self.root / "tiny.wav"), "wb") as wav:
            wav.setparams((1, 2, 8000, 0, "NONE", ""))
            wav.writeframes(bytes(2 * 257))
        with patch.object(main, "MEDIA_DIR", self.root):
            self.assertEqual((await http("/api/music/stream/tiny", ip="127.0.0.1"))[0], 200)
        with patch.object(main, "MEDIA_DIR", self.root), patch.object(main, "CONSOLE_TOKEN", "test"):
            self.assertEqual((await http("/api/music/stream/missing", token="test"))[0], 404)
            self.assertEqual((await http("/api/music/stream/tiny", ip="10.0.0.5"))[0], 401)
            status, blob, headers = await http("/api/music/stream/tiny", token="test", ip="10.0.0.5")
            self.assertEqual(status, 200)
            self.assertEqual(blob[:2], b"AD")
            self.assertEqual(len(main.audio_stream.decode_stream(blob)), 257)
            self.assertEqual(headers["content-type"], "application/octet-stream")
            self.assertEqual(headers["x-audio-format"], "ima-adpcm-block-v1")
            self.assertEqual(headers["x-sample-rate"], "8000")
            self.assertEqual(headers["x-block-samples"], "256")
            self.assertEqual(headers["cache-control"], "no-store")
            self.assertEqual(self.db.list_audit()[0]["action"], "music_stream")

    async def test_no_token_limits_control_and_stream_to_localhost(self):
        remote = "10.0.0.5"
        for path, data in (("/api/control", {"cmd_led": 1}), ("/api/music/stream/test", None)):
            code, body, _ = await http(path, data, ip=remote)
            self.assertEqual(code, 403)
            self.assertEqual(body, {"ok": False, "detail": "未配置 CONSOLE_TOKEN：仅允许本机访问控制与取流"})
        self.assertEqual(self.db.list_commands(), [])
        self.assertEqual([(r["ip"], r["action"], r["result"]) for r in self.db.list_audit()],
                         [(remote, "auth_local_only", "denied")] * 2)
        tracks_code = 200 if main.audio_stream is not None else 503
        self.assertEqual((await http("/api/music/tracks", ip=remote))[0], tracks_code)
        for path in ("/api/health", "/api/history", "/api/alarms", "/api/commands", "/console?d=test"):
            self.assertEqual((await http(path, ip=remote))[0], 200)
        for ip in ("127.0.0.1", "::1", "localhost"):
            self.assertEqual((await http("/api/control", {"cmd_led": 1}, ip=ip))[0], 200)

    async def test_token_and_audit(self):
        with patch.object(main, "CONSOLE_TOKEN", "test"):
            self.assertEqual((await http("/api/health"))[0], 200)
            for path, data in (("/api/control", {}), ("/api/music/stream/unknown", None)):
                for token in (None, "wrong"):
                    code, body, _ = await http(path, data, token=token)
                    self.assertEqual((code, body), (401, {"ok": False, "detail": "unauthorized"}))
            code, data, _ = await http("/api/control", {"cmd_led": 1}, token="test")
            self.assertEqual(code, 200)
            rows = self.db.list_audit()
            self.assertEqual(sum(r["result"] == "unauthorized" for r in rows), 4)
            self.assertTrue(any(r["cmd_id"] == data["cmd_id"] and r["ip"] == "127.0.0.1"
                                and r["action"] == "control" and r["result"] == "pending" for r in rows))
            self.assertEqual((await http("/api/control", {"cmd_led": 0}, ip="10.0.0.5"))[0], 401)
            self.assertEqual((await http("/api/control", {"cmd_led": 0}, token="test", ip="10.0.0.5"))[0], 200)

    async def test_unavailable_audit_does_not_block_control(self):
        conn = sqlite3.connect(self.db.path)
        try:
            conn.execute("CREATE TRIGGER fail_audit BEFORE INSERT ON audit_log "
                         "BEGIN SELECT RAISE(ABORT, 'unavailable'); END")
        finally:
            conn.close()
        with self.assertLogs(level="ERROR"):
            status, response, _ = await http("/api/control", {"cmd_led": 1})
        self.assertEqual(status, 200)
        self.assertEqual(self.db.get_command(response["cmd_id"])["status"], "applied")

    async def test_shared_rate_limit_and_reset(self):
        with patch.object(main, "RATE_LIMIT_MAX", 1):
            self.assertEqual((await http("/api/control", {"cmd_fan": 1}))[0], 200)
            code, body, _ = await http("/api/music/stream/unknown")
            self.assertEqual((code, body), (429, {"ok": False, "detail": "rate_limited"}))
            self.assertEqual(self.db.list_audit()[0]["result"], "rate_limited")
            self.assertEqual((await http("/api/control", {"cmd_led": 1}, ip="::1"))[0], 200)
            main._window_end = 0
            self.assertEqual((await http("/api/control", {"cmd_led": 1}))[0], 200)


if __name__ == "__main__":
    unittest.main()
