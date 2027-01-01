import ast
import json
import unittest
from pathlib import Path

from wire import Frame, crc32c, dumps, loads, Fault, CODE, REG, Stream
from simulator import Client, Device, DEFAULTS, export_template, import_template, validate


class WireTests(unittest.TestCase):
    def test_crc_and_cbor(self):
        self.assertEqual(crc32c(b"123456789"), 0xE3069283)
        self.assertEqual(dumps({1: -2, 2: True}).hex(), "a2012102f5")
        for bad in ("a201010102", "1817", "0001", "9f", "4100ff", "1a00"):
            with self.assertRaises(Fault):
                loads(bytes.fromhex(bad))

    def test_vector(self):
        vector = json.loads((REG.parent / "vectors.json").read_text(encoding="utf-8"))
        for v in vector["frames"]:
            line = (v["line"] + "\r\n").encode()
            frame = Frame.parse(line)
            self.assertEqual(frame.cmd, CODE[v["cmd"]])
            self.assertEqual(frame.flags, v["flags"])
            self.assertEqual((frame.sid,frame.seq), (v["sid"],v["seq"]))
            self.assertEqual(int(v["crc32c"],16),
                             crc32c(__import__("base64").urlsafe_b64decode(
                                 v["line"][5:]+"===")[:-4]))
            self.assertEqual(frame.body.hex(), v["body_hex"])
            self.assertEqual(frame.line(), line)

    def test_corruption_resync(self):
        line = Frame(1, 0, 1, dumps({0: 1})).line()
        bad = line[:-4] + (b"AA" if line[-4:-2] != b"AA" else b"BB") + b"\r\n"
        with self.assertRaises(Fault):
            Frame.parse(bad)
        stream = Stream()
        packets = []
        for byte in b"console\r\n" + bad + b"x"*400 + b"\n" + line*2:
            packets.extend(stream.feed(bytes([byte])))
        self.assertEqual([p.line() for p in packets], [line, line])
        self.assertLessEqual(len(stream.buf), 320)

    def test_gui_static_boundary(self):
        tree = ast.parse(Path("gui.py").read_text(encoding="utf-8"))
        imports = {s.name for n in ast.walk(tree) if isinstance(n, ast.Import) for s in n.names}
        imports.update(n.module for n in ast.walk(tree) if isinstance(n, ast.ImportFrom))
        self.assertFalse(imports & {"socket", "serial", "subprocess", "requests", "urllib"})
        self.assertIn("tkinter", imports)
        names = {n.name for n in ast.walk(tree) if isinstance(n, ast.FunctionDef)}
        self.assertTrue({"connect","stage","save","restore","network","read","transfer"} <= names)
        tabs = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n,ast.Assign)
                    and any(getattr(t,"id",None)=="TABS" for t in n.targets))
        self.assertCountEqual(sum(tabs.values(),[]),list(DEFAULTS))

    def test_gui_field_conversions_without_tk(self):
        # Exercise pure entry parsing functions with no display dependency.
        tree = ast.parse(Path("gui.py").read_text(encoding="utf-8"))
        tree.body = [n for n in tree.body if isinstance(n,ast.FunctionDef)
                     and n.name in {"parse","display"}]
        from decimal import Decimal, InvalidOperation
        from simulator import FIELDS
        import re
        scope = dict(Decimal=Decimal,InvalidOperation=InvalidOperation,FIELDS=FIELDS,
                     re=re,Fault=Fault)
        exec(compile(tree,"gui.py","exec"),scope)
        for k,v in DEFAULTS.items():
            if k!="credential":
                self.assertEqual(scope["parse"](k,scope["display"](k,v)),v)
        self.assertEqual(scope["display"]("credential",True),"●●●●●●●●")
        with self.assertRaises(Fault):
            scope["parse"]("tilt","30.099")


class Simulation(unittest.TestCase):
    def setUp(self):
        self.d = Device()
        self.c = Client(self.d)
        caps = self.c.connect()
        self.assertEqual(caps["profile"], "sim-v1")
        self.assertEqual(self.c.read(), DEFAULTS)

    def test_version_and_capability(self):
        for bad in (Device(version=2), Device(schema=2)):
            with self.assertRaisesRegex(Fault, "VERSION"):
                Client(bad).connect()
        self.assertEqual(len(self.c.caps["fields"]),len(DEFAULTS))

    def test_commit_is_offline_and_duplicate_tx_is_idempotent(self):
        changes = self.c.stage({"port": 1883})
        self.assertEqual(changes["port"], [8883,1883])
        self.assertEqual(self.c.read()["port"],8883)
        tid = self.c.tx
        self.assertEqual(self.c.commit(),1)
        self.assertEqual(self.c.commit(),1)
        self.assertEqual(self.c.status(tid)["rev"],1)
        self.assertEqual(self.d.network_tests,0)
        self.assertEqual(self.c.test_network(),"SIMULATED_ONLY")
        self.assertEqual(self.d.network_tests,1)
        self.assertEqual(self.c.read()["port"],1883)

    def test_rollback_and_reset(self):
        self.c.stage({"device":"demo-02"})
        self.c.commit()
        self.c.stage({"port":1883})
        self.c.commit()
        self.c.stage({}, "ROLLBACK")
        self.assertEqual(self.c.commit(),3)
        self.assertEqual(self.c.read()["device"],"demo-02")
        self.assertEqual(self.c.read()["port"],8883)
        self.c.stage({}, "FACTORY_RESET")
        self.c.commit()
        self.assertEqual(self.c.read(),DEFAULTS)
        with self.assertRaisesRegex(Fault, "NO_HISTORY"):
            self.c.stage({},"ROLLBACK")

    def test_power_interruption(self):
        for point, expected in (("before_marker",8883), ("after_marker",1883)):
            with self.subTest(point=point):
                dev = Device()
                c = Client(dev)
                c.connect()
                c.stage({"port":1883})
                dev.fault = point
                with self.assertRaises(ConnectionError):
                    c.commit()
                tid = c.tx
                c.connect()
                self.assertEqual(c.read()["port"],expected)
                self.assertEqual(c.status(tid)["state"], "COMMITTED" if expected==1883 else "UNKNOWN")

    def test_loss_crc_duplicate_ack_and_timeout(self):
        for mode in ("drop", "crc", "lose_ack"):
            with self.subTest(mode=mode):
                self.c.stage({"rate": self.d.revision + 25})
                old = self.d.revision
                self.c.fault = mode
                self.assertEqual(self.c.commit(),old+1)
                self.assertEqual(self.d.revision,old+1)
                self.assertEqual(self.c.retries,1)
        self.c.fault = "timeout"
        with self.assertRaisesRegex(Fault,"TIMEOUT"):
            self.c.read()

    def test_large_and_invalid_parts(self):
        modified = dict(DEFAULTS, ssid="test-lab", credential=True, ip_mode="Static",
                        host="office.example.invalid",device="device-name-abcdefghijklmnopqrst",
                        region="local-regional-sandbox-0001",temp_min=-1250,temp_max=2540)
        self.c.stage(modified)
        self.c.commit()
        self.assertEqual(self.c.read(), modified)
        self.assertTrue(self.c.parts_sent > 1)
        self.assertTrue(self.c.parts_read > 1)
        with self.assertRaisesRegex(Fault, "TRANSFER"):
            self.c.request("PUT_PART",{0:99,1:1,2:b"x"},1,2)

    def test_conflict_and_abort(self):
        self.c.stage({"log":"WARN"})
        self.c.abort()
        self.assertEqual(self.c.read(), DEFAULTS)
        self.c.stage({"log":"WARN"})
        self.d.revision += 1
        with self.assertRaisesRegex(Fault, "STALE_REV"):
            self.c.commit()

    def test_raw_frame_crc_failure_never_changes_state(self):
        raw = Frame(CODE["FACTORY_RESET"],self.c.sid,self.c.seq+1,
                    dumps({0:bytes(16),1:0})).line()
        with self.assertRaisesRegex(Fault,"BAD_CRC"):
            self.d.exchange(raw[:9]+b"Z"+raw[10:])
        self.assertEqual(self.d.revision,0)
        self.assertIsNone(self.d.tx)

    def test_tampered_preview_and_bad_fragment(self):
        self.c.stage({"log":"DEBUG"})
        with self.assertRaisesRegex(Fault,"BAD_STATE"):
            self.c.request("COMMIT",{0:self.c.tx,1:b"invalid"})
        self.c.request("PUT_PART",{0:123,1:CODE["STAGE"],2:b"x"})
        with self.assertRaisesRegex(Fault,"TRANSFER"):
            self.c.request("FINISH_PARTS",{0:123,1:1,2:0})
        self.assertEqual(self.c.read(), DEFAULTS)

    def test_template_and_private_fields(self):
        document = export_template(dict(DEFAULTS,ssid="DEMO-HIDDEN",credential=True))
        self.assertNotIn("DEMO-HIDDEN",document)
        self.assertNotIn("credential",document)
        self.assertEqual(import_template(document)["rate"], DEFAULTS["rate"])
        for invalid in ('{"schema":1,"schema":1}', '{"schema":1,"values":{"password":true}}',
                        '{"schema":1,"values":{"port":false}}','{"schema":2,"values":{}}'):
            with self.assertRaises(Fault):
                import_template(invalid)
        for patch in ({"credential":"DUMMY"}, {"password":None}, {"ssid":"test;"},
                      {"port":0},{"temp_min":3000},{"ip_mode":"Static","gateway":"192.0.3.1"}):
            with self.assertRaises(Fault):
                validate(dict(DEFAULTS, **patch))


if __name__ == "__main__":
    unittest.main(verbosity=2)
