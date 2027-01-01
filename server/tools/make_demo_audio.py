#!/usr/bin/env python3
"""生成三段原创合成示例：python server/tools/make_demo_audio.py。"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

SERVER = Path(__file__).resolve().parents[1]
if str(SERVER) not in sys.path:
    sys.path.insert(0, str(SERVER))

from audio_stream import SAMPLE_RATE, wav_bytes_from_pcm  # noqa: E402

MEDIA = SERVER / "media"


def tone(note: int, seconds: float, *, square: float = 0.0, decay: float = 0.0) -> list[float]:
    """十二平均律音高，短淡入淡出消除音符边界的突变。"""
    frequency = 440 * 2 ** ((note - 69) / 12)
    frames = round(seconds * SAMPLE_RATE)
    samples = []
    for i in range(frames):
        t = i / SAMPLE_RATE
        env = min(1, t / 0.012, (frames - i - 1) / (0.045 * SAMPLE_RATE))
        sine = math.sin(math.tau * frequency * t)
        mixed = (1 - square) * sine + square * math.copysign(1, sine)
        samples.append(mixed * env * math.exp(-decay * t))
    return samples


def chime() -> list[float]:
    # C4–E4–G4–C5，依次叠入，最后一个音保留 1.5 秒尾响。
    samples = [0.0] * (3 * SAMPLE_RATE)
    for beat, note in enumerate((60, 64, 67, 72)):
        start = beat * SAMPLE_RATE // 2
        for i, value in enumerate(tone(note, 3 - beat / 2, decay=2.2)):
            samples[start + i] += 0.65 * value
    return samples


def scale() -> list[float]:
    return [x for note in (60, 62, 64, 65, 67, 69, 71, 72)
            for x in tone(note, 0.5, square=0.05)]


def loop() -> list[float]:
    bass = [x for note in (45, 41, 43, 40) for x in tone(note, 0.75, decay=1.3)]
    melody = [x for note in (64, 69, 67, 72, 71, 62, 67, 64)
              for x in tone(note, 0.375, decay=2.5)]
    return [0.45 * low + 0.55 * high for low, high in zip(bass, melody, strict=True)] * 2


def main() -> None:
    MEDIA.mkdir(parents=True, exist_ok=True)
    for track_id, title, synth in (
        ("demo_chime", "晨光和弦", chime),
        ("demo_scale", "八级音阶", scale),
        ("demo_loop", "巡航回环", loop),
    ):
        wav = MEDIA / f"{track_id}.wav"
        meta = MEDIA / f"{track_id}.json"
        pcm = [round(12000 * x) for x in synth()]
        wav.write_bytes(wav_bytes_from_pcm(pcm))
        info = {"title": title, "artist": "NLEF407 Demo"}
        meta.write_text(json.dumps(info, ensure_ascii=False, indent=2) + "\n",
                        encoding="utf-8", newline="\n")
        for path in (wav, meta):
            print(f"{path.name}: {path.stat().st_size} bytes")


if __name__ == "__main__":
    main()
