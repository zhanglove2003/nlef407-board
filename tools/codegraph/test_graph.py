"""Integration tests for the cold-chain graph. Run on the analysis host."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
NS = "{http://graphml.graphdrawing.org/xmlns}"


class FirmwareGraph(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.out = Path(tmp.name)
        cls.command = [sys.executable, str(HERE / "generate.py"), "--out", str(cls.out)]
        subprocess.run(cls.command, check=True, cwd=cls.out)
        cls.data = json.loads((cls.out / "firmware.json").read_bytes())
        cls.nodes = {n["id"]: n for n in cls.data["nodes"]}
        cls.edges = cls.data["edges"]

    def link(self, a, kind, b, line=None):
        matches = [e for e in self.edges if e["kind"] == kind
                   and self.nodes[e["source"]]["name"] == a
                   and self.nodes[e["target"]]["name"] == b]
        self.assertTrue(matches, (a, kind, b))
        if line:
            self.assertIn(line, [e["line"] for e in matches], (a, kind, b))

    def test_build_scope(self):
        production = {n["name"] for n in self.nodes.values()
                      if n["kind"] == "file" and n["role"] == "production"}
        self.assertEqual(production, {"app_main.c", "app_monitor.c", "iot_mqtt.c",
                                      "sensor_drv.c", "voice_drv.c", "algo_core.c", "aliyun_auth.c"})
        self.link("BUILD.gn", "builds", "voice_drv.c")
        self.link("firmware", "contains", "algo")
        self.link("sensor_drv.c", "includes", "i2c_if.h", 20)
        self.link("iot_mqtt.c", "includes", "device_triples.example.h", 27)
        self.link("iot_mqtt.c", "optional_include", "device_triples.h", 24)
        self.link("test_algo.c", "defines", "main")

    def test_entry_and_async_edges(self):
        self.link("APP_FEATURE_INIT", "registers", "ColdChainReg", 138)
        self.link("ColdChainReg", "registers", "ColdChainEntry", 130)
        self.link("ColdChainReg", "registers", "ColdChainExit", 131)
        self.link("ColdChainEntry", "calls", "app_monitor_task")
        self.link("iot_mqtt_start", "starts_thread", "mqtt_task", 526)
        self.link("voice_drv_init", "starts_thread", "voice_task", 244)
        self.link("mqtt_connect_once", "registers", "property_set_callback", 353)
        self.link("mqtt_connect_once", "registers", "mqtt_disconnect_callback", 336)
        self.link("property_set_callback", "calls", "handle_property_set", 269)
        self.link("handle_property_set", "calls", "app_monitor_set_temp_max", 213)
        direct = {(self.nodes[e["source"]]["name"], self.nodes[e["target"]]["name"])
                  for e in self.edges if e["kind"] == "calls"}
        self.assertNotIn(("iot_mqtt_start", "mqtt_task"), direct)
        self.assertNotIn(("ColdChainReg", "ColdChainEntry"), direct)
        self.assertFalse(any(b == "hdf_stub_log" for _, b in direct))

    def test_hardware_config_and_types(self):
        self.link("app_monitor_task", "calls", "monitor_sample", 636)
        self.link("monitor_sample", "calls", "sht3x_read", 311)
        self.link("sht3x_read", "calls", "i2c_read", 168)
        self.link("i2c_read", "calls", "I2cTransfer", 63)
        self.link("monitor_sample", "calls", "nfc_poll_unlock", 343)
        self.link("play_clip_blocking", "calls", "AudioPlayerStart", 176)
        self.link("wifi_connect_forever", "calls", "WifiStaConnect", 441)
        self.link("mqtt_connect_once", "calls", "MqttApiSubscribe", 354)
        self.link("app_monitor_task", "uses_config", "APP_TICK_MS", 643)
        self.link("ColdChainNetCmd", "uses_type", "app_telemetry_t")
        self.link("i2c_read", "uses_type", "I2cMsg")
        self.link("app_monitor.h", "declares", "app_monitor_task")
        self.link("test_movavg", "calls", "algo_movavg_push", 68)
        apis = {n["name"] for n in self.nodes.values() if n["kind"] == "interface"}
        self.assertTrue({"GpioWrite", "PwmOpen", "OledInit", "I2cTransfer", "osThreadNew"} <= apis)
        self.assertIn("voice_clip_t", {n["name"] for n in self.nodes.values() if n["kind"] == "type"})

    def test_config_aliases(self):
        self.link("ALGO_FILTER_N", "aliases", "APP_FILTER_N", 32)
        self.link("MQTT_TASK_STACK", "aliases", "APP_MQTT_PUB_TASK_STACK", 55)

    def test_private_header_is_never_included(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shutil.copytree(HERE, root / "tools/codegraph", ignore=shutil.ignore_patterns("__pycache__"))
            for file in self.nodes.values():
                if file["kind"] == "file":
                    dest = root / file["path"]
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(ROOT / file["path"], dest)
            (root / "firmware/device_triples.h").write_text("#error unexpected_private_header\n")
            subprocess.run([sys.executable, str(root / "tools/codegraph/generate.py"),
                            "--out", str(self.out), "--check"], check=True)

    def test_integrity_and_locations(self):
        self.assertEqual(len(self.nodes), len(self.data["nodes"]))
        self.assertEqual(len({tuple(sorted(e.items())) for e in self.edges}), len(self.edges))
        lengths = {n["path"]: len((ROOT / n["path"]).read_bytes().splitlines())
                   for n in self.nodes.values() if n["kind"] == "file"}
        for e in self.edges:
            self.assertIn(e["source"], self.nodes)
            self.assertIn(e["target"], self.nodes)
            if e["kind"] != "contains":
                self.assertTrue(0 < e["line"] <= lengths[e["path"]], e)
        for n in self.nodes.values():
            if n.get("line"):
                self.assertTrue(0 < n["line"] <= lengths[n["path"]], n)
        self.assertFalse(any(n.get("path") == "firmware/device_triples.h"
                             for n in self.nodes.values() if n["kind"] == "file"))

    def test_import_and_privacy(self):
        xml = ET.parse(self.out / "firmware.graphml")
        ids = {x.get("id") for x in xml.iter(NS + "node")}
        links = list(xml.iter(NS + "edge"))
        self.assertEqual(len(ids), len(self.nodes))
        self.assertEqual(len(links), len(self.edges))
        for item in links:
            self.assertIn(item.get("source"), ids)
            self.assertIn(item.get("target"), ids)
        # Decode GraphML by its key definitions independently of the writer.
        keys = {k.get("id"): (k.get("attr.name"), k.get("attr.type")) for k in xml.iter(NS + "key")}

        def decode(element):
            fields = {}
            for value in element.findall(NS + "data"):
                name, typ = keys[value.get("key")]
                fields[name] = int(value.text) if typ == "int" else value.text
            return fields

        stable_ids = {}
        for element in xml.iter(NS + "node"):
            fields = decode(element)
            uid = fields["id"] = fields.pop("uid")
            fields["name"] = fields.pop("label")
            stable_ids[element.get("id")] = uid
            self.assertEqual(fields, self.nodes[uid])
        self.assertEqual(set(stable_ids.values()), set(self.nodes))
        for element, expected in zip(links, self.edges):
            self.assertEqual(dict(decode(element), source=stable_ids[element.get("source")],
                                  target=stable_ids[element.get("target")]), expected)
        svg = ET.parse(self.out / "overview.svg").getroot()
        self.assertTrue(svg.tag.endswith("}svg"))
        self.assertNotIn("源码路径已改变", "".join(svg.itertext()))
        for f in self.out.iterdir():
            text = f.read_text(encoding="utf-8")
            for bad in ("MASKED", "/tmp/", "/usr/include/", "#define ", "k_voice_temp_alarm"):
                self.assertNotIn(bad, text, f.name)

    def test_reproducible_and_detects_stale_output(self):
        subprocess.run(self.command + ["--check"], check=True)
        file = self.out / "firmware.json"
        original = file.read_bytes()
        try:
            file.write_bytes(b"{}")
            bad = subprocess.run(self.command + ["--check"], capture_output=True)
            self.assertEqual(bad.returncode, 1)
            self.assertEqual(file.read_bytes(), b"{}")
        finally:
            file.write_bytes(original)


if __name__ == "__main__":
    unittest.main(verbosity=2)
