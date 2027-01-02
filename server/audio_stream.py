"""流式点歌：protocol/audio/ima_block_v1.md 块格式、音源转换和曲目目录。

标称 256 样本：负载 128 B，含头 144 B/32 ms；纯负载 4000 B/s，含头 4500 B/s（36 kbit/s），未含 HTTP/TCP/串口/Wi-Fi 开销，非实测稳定安全线。
"""
from __future__ import annotations

import io
import json
import re
import shutil
import struct
import subprocess
import wave
from collections.abc import Iterable, Iterator, Sequence
from itertools import islice
from pathlib import Path

SAMPLE_RATE = 8000
BLOCK_SAMPLES = 256
FORMAT_NAME = "ima-adpcm-block-v1"
_HEADER = struct.Struct("<2sBBHHHhBBH")
HEADER_BYTES = _HEADER.size
_MAX_SAMPLES = 1024
_LAST = 1
_LOW_FIRST = 2


class AdpcmError(ValueError):
    """音频块、PCM 参数或音源转换错误。"""


# 与 tools/gen_ima_vectors.py 和固件 voice_drv.c 一致。
INDEX_TABLE: tuple[int, ...] = (
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
)

STEP_TABLE: tuple[int, ...] = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)


def _advance(state, code):
    predictor, index = state
    step = STEP_TABLE[index]
    delta = step >> 3
    if code & 4:
        delta += step
    if code & 2:
        delta += step >> 1
    if code & 1:
        delta += step >> 2
    predictor += -delta if code & 8 else delta
    index += INDEX_TABLE[code]
    return max(-32768, min(32767, predictor)), max(0, min(88, index))


def _quantize(sample, state):
    predictor, index = state
    step = STEP_TABLE[index]
    code = 8 if sample < predictor else 0
    diff = abs(sample - predictor)
    for bit, threshold in ((4, step), (2, step >> 1), (1, step >> 2)):
        if diff >= threshold:
            code |= bit
            diff -= threshold
    return code


def _check_block_size(size: int) -> None:
    if not isinstance(size, int) or not 1 <= size <= _MAX_SAMPLES:
        raise AdpcmError("block_samples")


def encode_block(pcm: Sequence[int], seq: int, state: tuple[int, int], last: bool,
                 block_samples: int | None = None) -> tuple[bytes, tuple[int, int]]:
    """编码恰好 len(pcm) 个新样本；可选 block_samples 仅限制块容量。"""
    n = len(pcm)
    _check_block_size(n)
    if block_samples is not None:
        _check_block_size(block_samples)
        if n > block_samples:
            raise AdpcmError("block_samples")
    if not isinstance(seq, int) or not 0 <= seq <= 65535:
        raise AdpcmError("seq")
    if (len(state) != 2 or not all(isinstance(x, int) for x in state)
            or not -32768 <= state[0] <= 32767 or not 0 <= state[1] <= 88):
        raise AdpcmError("state")

    payload = bytearray((n + 1) // 2)
    flags = _LOW_FIRST | (_LAST if last else 0)
    header = _HEADER.pack(b"AD", 1, flags, seq, SAMPLE_RATE, n, *state, 0, len(payload))
    for i, sample in enumerate(pcm):
        if not isinstance(sample, int) or not -32768 <= sample <= 32767:
            raise AdpcmError("PCM16 sample out of range")
        code = _quantize(sample, state)
        payload[i // 2] |= code << (4 * (i % 2))
        state = _advance(state, code)
    return header + payload, state


def _encode_blocks(samples: Iterable[int], block_samples: int) -> Iterator[bytes]:
    # 预读一个样本，整块结尾也能正确标 last；不产生额外空块。
    _check_block_size(block_samples)
    source = iter(samples)
    state, seq = (0, 0), 0
    first = next(source, None)
    while first is not None:
        chunk = [first, *islice(source, block_samples - 1)]
        first = next(source, None)
        block, state = encode_block(chunk, seq, state, first is None)
        yield block
        seq = (seq + 1) & 0xffff


def encode_stream(pcm: Sequence[int], block_samples: int = BLOCK_SAMPLES) -> bytes:
    return b"".join(_encode_blocks(pcm, block_samples))


def parse_header(data: bytes | bytearray | memoryview) -> dict:
    """校验缓冲区首块，payload 引用原始数据，后续块不属于本次结果。"""
    view = memoryview(data).cast("B")
    if len(view) < HEADER_BYTES:
        raise AdpcmError("truncated header")
    magic, version, flags, seq, rate, n, pred, idx, reserved, size = _HEADER.unpack_from(view)
    if magic != b"AD":
        raise AdpcmError("magic")
    if version != 1:
        raise AdpcmError("version")
    if flags not in (_LOW_FIRST, _LOW_FIRST | _LAST):
        raise AdpcmError("flags")
    if rate != SAMPLE_RATE:
        raise AdpcmError("sample_rate")
    _check_block_size(n)
    if idx > 88:
        raise AdpcmError("step_index")
    if reserved:
        raise AdpcmError("reserved")
    if size != (n + 1) // 2:
        raise AdpcmError("payload_len")
    total = HEADER_BYTES + size
    if len(view) < total:
        raise AdpcmError("truncated payload")
    return {
        "magic": magic, "version": version, "flags": flags, "last": bool(flags & _LAST),
        "seq": seq, "sample_rate": rate, "block_samples": n,
        "initial_predictor": pred, "initial_step_index": idx, "payload_len": size,
        "payload": view[HEADER_BYTES:total], "total_bytes": total,
    }


def decode_block(data: bytes | bytearray | memoryview) -> tuple[list[int], dict]:
    header = parse_header(data)
    state = header["initial_predictor"], header["initial_step_index"]
    payload = header["payload"]
    pcm = []
    for i in range(header["block_samples"]):
        code = (payload[i // 2] >> (4 * (i % 2))) & 15
        state = _advance(state, code)
        pcm.append(state[0])
    return pcm, header


def decode_stream(data: bytes) -> list[int]:
    """只接受完整新流；单块独立恢复请使用 decode_block。"""
    view = memoryview(data)
    pcm = []
    pos = seq = 0
    while pos < len(view):
        samples, header = decode_block(view[pos:])
        if header["seq"] != seq:
            raise AdpcmError("seq")
        if pos == 0 and (header["initial_predictor"] or header["initial_step_index"]):
            raise AdpcmError("initial state")
        pcm.extend(samples)
        pos += header["total_bytes"]
        seq = (seq + 1) & 0xffff
        if header["last"]:
            if pos != len(view):
                raise AdpcmError("trailing bytes")
            return pcm
    raise AdpcmError("missing last block")


def _track_samples(path: Path) -> Iterator[int]:
    # 原生 WAV 分段读取，不依赖 ffmpeg，也不在整个播放期间持有整首 PCM。
    if path.suffix.lower() == ".wav":
        try:
            wav = wave.open(str(path), "rb")
        except (wave.Error, EOFError):
            pass  # wave 不支持的 WAV 编码交给 ffmpeg。
        except OSError as exc:
            raise AdpcmError("cannot open WAV") from exc
        else:
            with wav:
                if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (1, 2, SAMPLE_RATE):
                    remaining = wav.getnframes()
                    while remaining:
                        count = min(remaining, 4096)
                        raw = wav.readframes(count)
                        if len(raw) != count * 2:
                            raise AdpcmError("truncated WAV")
                        yield from struct.unpack(f"<{count}h", raw)
                        remaining -= count
                    return

    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise AdpcmError("ffmpeg not available")
    cmd = [ffmpeg, "-v", "error", "-i", str(path.resolve()),
           "-ac", "1", "-ar", str(SAMPLE_RATE), "-f", "s16le", "-"]
    try:
        raw = subprocess.run(cmd, capture_output=True, check=True, timeout=30).stdout
    except (OSError, subprocess.SubprocessError) as exc:
        raise AdpcmError("ffmpeg conversion failed") from exc
    if len(raw) % 2:
        raise AdpcmError("truncated PCM16")
    for (sample,) in struct.iter_unpack("<h", raw):
        yield sample


def load_track_pcm(track_path: str | Path) -> tuple[list[int], int]:
    return list(_track_samples(Path(track_path))), SAMPLE_RATE


def iter_stream_blocks(track_path: str | Path, block_samples: int = BLOCK_SAMPLES) -> Iterator[bytes]:
    yield from _encode_blocks(_track_samples(Path(track_path)), block_samples)


def wav_bytes_from_pcm(pcm: Sequence[int], sample_rate: int = SAMPLE_RATE) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(sample_rate)
        wav.writeframes(struct.pack(f"<{len(pcm)}h", *pcm))
    return buf.getvalue()


def estimate_duration_ms(pcm_len: int) -> int:
    return pcm_len * 1000 // SAMPLE_RATE


def _metadata(path: Path) -> dict:
    if path.is_symlink() or not path.is_file():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    if not isinstance(data, dict):
        return {}
    return {k: v for k, v in data.items() if isinstance(v, str) and v.strip()}


def _catalog(media_dir: str | Path) -> Iterator[tuple[Path, dict]]:
    # 标称码率按整块计算，不受最后一块长短影响。
    block_bytes = HEADER_BYTES + (BLOCK_SAMPLES + 1) // 2
    bitrate_bps = round(block_bytes * 8 * SAMPLE_RATE / BLOCK_SAMPLES)
    # 仅暴露目录内的常规文件；不同文件名归一化到同一 ID 时以排序首项为准。
    seen = set()
    for path in sorted(Path(media_dir).glob("*.wav"), key=lambda p: p.name):
        if path.name.startswith("_") or path.is_symlink() or not path.is_file():
            continue
        track_id = re.sub(r"[^A-Za-z0-9_-]", "_", path.stem)[:32]
        if track_id in seen:
            continue
        try:
            with wave.open(str(path), "rb") as wav:
                rate, frames = wav.getframerate(), wav.getnframes()
        except (OSError, EOFError, wave.Error):
            continue
        if rate <= 0 or frames <= 0:
            continue
        seen.add(track_id)
        meta = _metadata(path.with_name(track_id + ".json"))
        yield path, {
            "id": track_id, "title": meta.get("title", path.name),
            "artist": meta.get("artist", "NLEF407 Demo"),
            "duration_ms": frames * 1000 // rate, "sample_rate": SAMPLE_RATE,
            "block_samples": BLOCK_SAMPLES, "bitrate_bps": bitrate_bps,
            "stream_path": f"/api/music/stream/{track_id}",
        }


def list_tracks(media_dir: str | Path) -> list[dict]:
    return [track for _, track in _catalog(media_dir)]


def _valid_id(track_id: str) -> bool:
    return isinstance(track_id, str) and re.fullmatch(r"[A-Za-z0-9_-]{1,32}", track_id) is not None


def get_track(media_dir: str | Path, track_id: str) -> dict | None:
    if not _valid_id(track_id):
        return None
    return next((t for t in list_tracks(media_dir) if t["id"] == track_id), None)


def resolve_track_path(media_dir: str | Path, track_id: str) -> Path | None:
    """按相同曲目白名单定位未归一化的原文件名，不拼接请求路径。"""
    if not _valid_id(track_id):
        return None
    return next((path for path, t in _catalog(media_dir) if t["id"] == track_id), None)
