"""IMA v1 与冻结向量、合成演示曲、可选 ffmpeg 的互操作测试。"""
from __future__ import annotations

import json
import math
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from server import audio_stream as audio  # noqa: E402
from tools import gen_ima_vectors as reference  # noqa: E402

VECTORS = ROOT / "protocol" / "audio" / "vectors"
MEDIA = ROOT / "server" / "media"
CHIME = MEDIA / "demo_chime.wav"


class CodecTests(unittest.TestCase):
    def test_frozen_vectors(self):
        expected = json.loads((VECTORS / "expected_pcm.json").read_text(encoding="utf-8"))
        for name, sizes in (
            ("sine_440_0p5s.bin", [256] * 16),
            ("ramp_silence_odd.bin", [256, 45]),
            ("zero_state_block.bin", [8]),
            ("state_continue_2blocks.bin", [256, 7]),
        ):
            with self.subTest(name=name):
                wire = (VECTORS / name).read_bytes()
                pcm = audio.decode_stream(wire)
                self.assertEqual(len(pcm), sum(sizes))
                self.assertEqual(pcm, expected[name])
                self.assertEqual(audio.encode_stream(pcm), wire)
                pos = 0
                for seq, n in enumerate(sizes):
                    h = audio.parse_header(memoryview(wire)[pos:])
                    self.assertEqual((h["magic"], h["version"], h["sample_rate"]), (b"AD", 1, 8000))
                    self.assertEqual(h["seq"], seq)
                    self.assertEqual(h["last"], seq == len(sizes) - 1)
                    self.assertEqual(h["flags"], 3 if h["last"] else 2)
                    self.assertEqual(h["block_samples"], n)
                    self.assertEqual(h["payload_len"], (n + 1) // 2)
                    self.assertIsInstance(h["payload"], memoryview)
                    self.assertEqual(len(h["payload"]), h["payload_len"])
                    self.assertEqual(h["total_bytes"], 16 + h["payload_len"])
                    pos += h["total_bytes"]
                self.assertEqual(pos, len(wire))

    def test_state_continuation_and_odd_padding(self):
        pcm = [round(6000 * math.sin(i * 0.09)) for i in range(263)]
        wire = (VECTORS / "state_continue_2blocks.bin").read_bytes()
        first, state = audio.encode_block(pcm[:256], 0, (0, 0), False)
        self.assertEqual(state, (-4900, 40))
        last, _ = audio.encode_block(pcm[256:], 1, state, True, block_samples=256)
        self.assertEqual(first + last, wire)
        self.assertEqual(audio.encode_stream(pcm), wire)
        self.assertEqual(last[-1] >> 4, 0)
        single = audio.encode_stream(pcm, block_samples=1024)
        self.assertEqual(first[16:] + last[16:], single[16:])
        self.assertEqual(audio.decode_stream(wire), audio.decode_stream(single))
        changed = bytearray(last)
        changed[-1] |= 0xf0
        decoded, h = audio.decode_block(changed)
        self.assertEqual((h["initial_predictor"], h["initial_step_index"]), state)
        self.assertEqual(decoded, [-5194, -5461, -5634, -5791, -5934, -5960, -5983])

    def test_bad_vectors(self):
        for name in ("bad_magic.bin", "bad_payload_len.bin", "bad_step_index.bin"):
            with self.subTest(name=name):
                data = (VECTORS / name).read_bytes()
                for fn in (audio.parse_header, audio.decode_block, audio.decode_stream):
                    with self.assertRaises(audio.AdpcmError):
                        fn(data)

    def test_invalid_streams(self):
        good = (VECTORS / "zero_state_block.bin").read_bytes()
        for offset, value in ((2, 2), (3, 1), (3, 7), (3, 2), (4, 1), (6, 0),
                              (8, 0), (9, 4), (10, 1), (12, 1), (13, 1)):
            data = bytearray(good)
            data[offset] = value
            with self.subTest(offset=offset, value=value), self.assertRaises(audio.AdpcmError):
                audio.decode_stream(data)
        for length in range(len(good)):
            with self.assertRaises(audio.AdpcmError):
                audio.decode_stream(good[:length])
        with self.assertRaises(audio.AdpcmError):
            audio.decode_stream(good + good)
        for seq in (0, 2):
            data = bytearray((VECTORS / "state_continue_2blocks.bin").read_bytes())
            data[144 + 4] = seq
            with self.assertRaises(audio.AdpcmError):
                audio.decode_stream(data)

    def test_encoder_limits(self):
        self.assertEqual(audio.encode_stream([]), b"")
        self.assertEqual(audio.STEP_TABLE, reference.IMA_STEP_TABLE)
        self.assertEqual(audio.INDEX_TABLE, reference.IMA_INDEX_TABLE)
        self.assertEqual(len(audio.encode_stream([0] * 1024, 1024)), 528)
        for size in (0, -1, 1025):
            with self.assertRaises(audio.AdpcmError):
                audio.encode_stream([1], size)
        for pcm, seq, state in (([], 0, (0, 0)), ([0] * 1025, 0, (0, 0)),
                                ([32768], 0, (0, 0)), ([-32769], 0, (0, 0)),
                                ([0], 65536, (0, 0)), ([0], 0, (0, 89)),
                                ([0], 0, (-32769, 0))):
            with self.assertRaises(audio.AdpcmError):
                audio.encode_block(pcm, seq, state, True)

    def test_sequence_wrap(self):
        pcm = [500] * 65537
        wire = audio.encode_stream(pcm, block_samples=1)
        self.assertEqual(audio.parse_header(wire[-34:])["seq"], 65535)
        h = audio.parse_header(wire[-17:])
        self.assertEqual(h["seq"], 0)
        self.assertNotEqual(h["initial_predictor"], 0)
        self.assertEqual(len(audio.decode_stream(wire)), len(pcm))


class TrackTests(unittest.TestCase):
    def test_chime_round_trip(self):
        pcm, rate = audio.load_track_pcm(CHIME)
        self.assertEqual((len(pcm), rate), (24000, 8000))
        wire = audio.encode_stream(pcm)
        self.assertEqual(wire, b"".join(reference.encode_stream(pcm)))
        decoded = audio.decode_stream(wire)
        self.assertEqual(len(decoded), len(pcm))
        self.assertTrue(all(abs(x - y) <= 400 + 0.2 * abs(x) for x, y in zip(pcm, decoded)))

    def test_stream_blocks(self):
        blocks = list(audio.iter_stream_blocks(CHIME))
        self.assertEqual([len(b) for b in blocks], [144] * 93 + [112])
        self.assertEqual(sum(map(len, blocks)), 13504)
        self.assertEqual(audio.parse_header(blocks[-1])["block_samples"], 192)
        self.assertTrue(audio.parse_header(blocks[-1])["last"])
        pcm, _ = audio.load_track_pcm(CHIME)
        self.assertEqual(b"".join(blocks), audio.encode_stream(pcm))
        self.assertEqual(b"".join(audio.iter_stream_blocks(CHIME, 255)),
                         audio.encode_stream(pcm, 255))

    def test_native_wav_and_catalog(self):
        with patch.object(shutil, "which", side_effect=AssertionError("native WAV must not need ffmpeg")):
            tracks = {t["id"]: t for t in audio.list_tracks(MEDIA)}
            for track_id, duration in (("demo_chime", 3000), ("demo_scale", 4000), ("demo_loop", 6000)):
                with self.subTest(track_id=track_id):
                    path = audio.resolve_track_path(MEDIA, track_id)
                    self.assertEqual(path, MEDIA / f"{track_id}.wav")
                    pcm, rate = audio.load_track_pcm(path)
                    self.assertEqual(rate, 8000)
                    self.assertEqual(audio.estimate_duration_ms(len(pcm)), duration)
                    self.assertTrue(0 < max(map(abs, pcm)) <= 12000)
                    meta = json.loads(path.with_suffix(".json").read_text(encoding="utf-8"))
                    self.assertEqual(tracks[track_id], {
                        "id": track_id, "artist": meta["artist"], "title": meta["title"],
                        "duration_ms": duration, "sample_rate": 8000, "block_samples": 256,
                        "bitrate_bps": 36000, "stream_path": f"/api/music/stream/{track_id}",
                    })
                    self.assertEqual(audio.get_track(MEDIA, track_id), tracks[track_id])

    def test_bitrate_includes_header_and_odd_padding(self):
        with patch.object(audio, "BLOCK_SAMPLES", 255):
            track = audio.get_track(MEDIA, "demo_scale")
            self.assertEqual(track["bitrate_bps"], round((16 + 128) * 8 * 8000 / 255))

    def test_catalog_filters_and_lookup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            wav = audio.wav_bytes_from_pcm([0] * 1600, 16000)
            for name in ("z.wav", "a b.wav", "_ignore.wav"):
                (root / name).write_bytes(wav)
            (root / "broken.wav").write_bytes(b"invalid")
            (root / "a_b.json").write_text(json.dumps({"title": "Test"}), encoding="utf-8")
            tracks = audio.list_tracks(root)
            self.assertEqual([t["id"] for t in tracks], ["a_b", "z"])
            self.assertEqual(tracks[0]["duration_ms"], 100)
            self.assertEqual(tracks[0]["title"], "Test")
            self.assertEqual(tracks[1]["title"], "z.wav")
            self.assertEqual(tracks[1]["artist"], "NLEF407 Demo")
            self.assertEqual(audio.resolve_track_path(root, "a_b"), root / "a b.wav")
            for bad in ("", ".", "../z", "z.wav", "/z", "a b", "x" * 33, "z\n", "_ignore", "missing"):
                with self.subTest(track_id=bad):
                    self.assertIsNone(audio.get_track(root, bad))
                    self.assertIsNone(audio.resolve_track_path(root, bad))

    def test_resampling_with_and_without_ffmpeg(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "16k.wav"
            path.write_bytes(audio.wav_bytes_from_pcm([1200] * 16000, 16000))
            with patch.object(shutil, "which", return_value=None):
                with self.assertRaisesRegex(audio.AdpcmError, "^ffmpeg not available$"):
                    audio.load_track_pcm(path)
            if shutil.which("ffmpeg"):
                pcm, rate = audio.load_track_pcm(path)
                self.assertEqual(rate, 8000)
                self.assertAlmostEqual(len(pcm), 8000, delta=1)
                self.assertAlmostEqual(pcm[4000], 1200, delta=1)


if __name__ == "__main__":
    unittest.main()
