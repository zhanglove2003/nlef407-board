#!/usr/bin/env python3
"""Generate or verify the IMA block v1 wire fixtures (standard library only)."""

import argparse
import json
import math
import struct
from itertools import islice
from pathlib import Path

VECTORS = Path(__file__).resolve().parents[1] / "protocol" / "audio" / "vectors"
HEADER = struct.Struct("<2sBBHHHhBBH")
RATE = 8000
LAST = 1
LOW_FIRST = 2
MAX_SAMPLES = 1024
START = (0, 0)

IMA_INDEX_TABLE: tuple[int, ...] = (
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
)

IMA_STEP_TABLE: tuple[int, ...] = (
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
    step = IMA_STEP_TABLE[index]
    delta = step >> 3
    if code & 4:
        delta += step
    if code & 2:
        delta += step >> 1
    if code & 1:
        delta += step >> 2
    predictor += -delta if code & 8 else delta
    index += IMA_INDEX_TABLE[code]
    return max(-32768, min(32767, predictor)), max(0, min(88, index))


def _quantize(sample, state):
    predictor, index = state
    step = IMA_STEP_TABLE[index]
    code = 8 if sample < predictor else 0
    diff = abs(sample - predictor)
    for bit, threshold in ((4, step), (2, step >> 1), (1, step >> 2)):
        if diff >= threshold:
            code |= bit
            diff -= threshold
    return code


def ima_encode_block(samples, state, seq, is_last):
    """Return (wire_bytes, end_state); every input sample consumes one nibble."""
    n = len(samples)
    if not 1 <= n <= MAX_SAMPLES:
        raise ValueError("block_samples")
    if not 0 <= seq <= 65535:
        raise ValueError("seq")
    if not -32768 <= state[0] <= 32767 or not 0 <= state[1] <= 88:
        raise ValueError("state")
    if any(not -32768 <= x <= 32767 for x in samples):
        raise ValueError("PCM16 sample out of range")
    flags = LOW_FIRST | (LAST if is_last else 0)
    payload = bytearray((n + 1) // 2)
    header = HEADER.pack(b"AD", 1, flags, seq, RATE, n, *state, 0, len(payload))
    for i, sample in enumerate(samples):
        code = _quantize(sample, state)
        payload[i // 2] |= code << (4 * (i % 2))
        state = _advance(state, code)
    return header + payload, state


def encode_stream(samples, sample_rate=8000, block_samples=256):
    """Yield complete blocks from an iterable of PCM16, with one-sample lookahead."""
    if sample_rate != RATE:
        raise ValueError("sample_rate")
    if not 1 <= block_samples <= MAX_SAMPLES:
        raise ValueError("block_samples")
    source = iter(samples)
    first = next(source, None)
    if first is None:
        raise ValueError("empty stream")
    state, seq = START, 0
    while first is not None:
        chunk = [first, *islice(source, block_samples - 1)]
        first = next(source, None)
        block, state = ima_encode_block(chunk, state, seq, first is None)
        yield block
        seq = (seq + 1) & 0xffff


def ima_decode_stream(data, *, resume=False):
    """Return (PCM from complete blocks, block_count, error or None)."""
    samples = []
    pos = count = expected = 0
    while pos < len(data):
        if len(data) - pos < HEADER.size:
            return samples, count, "truncated header"
        magic, version, flags, seq, rate, n, pred, idx, reserved, size = HEADER.unpack_from(data, pos)
        pos += HEADER.size
        if magic != b"AD":
            return samples, count, "magic"
        if version != 1:
            return samples, count, "version"
        if flags not in (LOW_FIRST, LOW_FIRST | LAST):
            return samples, count, "flags"
        if (count or not resume) and seq != expected:
            return samples, count, "seq"
        if rate != RATE:
            return samples, count, "sample_rate"
        if not 1 <= n <= MAX_SAMPLES:
            return samples, count, "block_samples"
        if idx > 88:
            return samples, count, "step_index"
        if reserved:
            return samples, count, "reserved"
        if size != (n + 1) // 2:
            return samples, count, "payload_len"
        if pos + size > len(data):
            return samples, count, "truncated payload"
        state = pred, idx
        if not count and not resume and state != START:
            return samples, count, "initial state"
        for i in range(n):
            code = (data[pos + i // 2] >> (4 * (i % 2))) & 15
            state = _advance(state, code)
            samples.append(state[0])
        pos += size
        count += 1
        expected = (seq + 1) & 0xffff
        if flags & LAST:
            return samples, count, None if pos == len(data) else "trailing bytes"
    return samples, count, "missing last block"


def _inputs():
    # 4096 samples (0.512 s), despite the historical filename.
    return {
        "sine_440_0p5s.bin": [round(12000 * math.sin(2 * math.pi * 440 * i / RATE))
                              for i in range(4096)],
        "ramp_silence_odd.bin": [80 * min(i, 200 - i) for i in range(200)] + [0] * 101,
        "zero_state_block.bin": [0] * 8,
        "state_continue_2blocks.bin": [round(6000 * math.sin(i * 0.09)) for i in range(263)],
    }


def _replace(data, offset, value):
    return data[:offset] + bytes([value]) + data[offset + 1:]


def _negative(zero):
    return {
        "bad_magic.bin": (_replace(zero, 0, 0), "magic"),
        "bad_payload_len.bin": (_replace(zero, 14, 5), "payload_len"),
        "bad_step_index.bin": (_replace(zero, 12, 89), "step_index"),
    }


def generate():
    VECTORS.mkdir(parents=True, exist_ok=True)
    expected = {}
    for name, source in _inputs().items():
        data = b"".join(encode_stream(source))
        pcm, blocks, error = ima_decode_stream(data)
        if error:
            raise ValueError(f"{name}: {error}")
        expected[name] = pcm
        (VECTORS / name).write_bytes(data)
        print(f"{name}: {blocks} blocks, {len(pcm)} samples, {len(data)} bytes")
    for name, (data, error) in _negative((VECTORS / "zero_state_block.bin").read_bytes()).items():
        (VECTORS / name).write_bytes(data)
        print(f"{name}: {len(data)} bytes, reject {error}")
    path = VECTORS / "expected_pcm.json"
    path.write_text(json.dumps(expected, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"{path.name}: {path.stat().st_size} bytes")


def check():
    passed = failed = 0

    def verify(label, ok):
        nonlocal passed, failed
        if ok:
            passed += 1
        else:
            failed += 1
            print(f"FAIL: {label}")

    inputs = _inputs()
    expected = json.loads((VECTORS / "expected_pcm.json").read_text(encoding="utf-8"))
    verify("PCM keys", expected.keys() == inputs.keys())
    for name, source in inputs.items():
        data = (VECTORS / name).read_bytes()
        blocks = list(encode_stream(iter(source)))
        pcm, count, error = ima_decode_stream(data)
        verify(name + " bytes", data == b"".join(blocks))
        verify(name + " shape", not error and count == (len(source) + 255) // 256
               and len(pcm) == len(source))
        verify(name + " PCM", pcm == expected.get(name))
        verify(name + " re-encode", bool(pcm) and b"".join(encode_stream(pcm)) == data)
        # The first few codes saturate while the index rises from zero.
        peak, steady = {
            "sine_440_0p5s.bin": (12000, 1024),
            "ramp_silence_odd.bin": (256, 32),
            "zero_state_block.bin": (0, 0),
            "state_continue_2blocks.bin": (4000, 128),
        }[name]
        verify(name + " quantization", all(abs(x - y) <= (peak if i < 16 else steady)
               for i, (x, y) in enumerate(zip(source, pcm))))
        if len(source) % 2:
            verify(name + " zero padding", bool(data) and data[-1] < 16)
            verify(name + " ignore padding", bool(data) and
                   ima_decode_stream(data[:-1] + bytes([data[-1] | 0xf0])) == (pcm, count, None))
        if name == "state_continue_2blocks.bin":
            continuous = b"".join(encode_stream(source, block_samples=1024))
            single, _, err = ima_decode_stream(continuous)
            _, end = ima_encode_block(source[:256], START, 0, False)
            verify("header carries state", HEADER.unpack_from(blocks[1])[6:8] == end != START)
            verify("continuous nibbles", b"".join(b[16:] for b in blocks) == continuous[16:])
            verify("continuous PCM", not err and single == pcm)
            verify("resume", ima_decode_stream(blocks[1], resume=True) == (single[256:], 1, None))
            verify("skip seq", ima_decode_stream(_replace(data, 144 + 4, 2))[2] == "seq")

    zero = (VECTORS / "zero_state_block.bin").read_bytes()
    for name, (bad, reason) in _negative(zero).items():
        stored = (VECTORS / name).read_bytes()
        verify(name, stored == bad and ima_decode_stream(stored) == ([], 0, reason))
    for offset, value, reason in (
        (2, 2, "version"), (3, 1, "flags"), (3, 7, "flags"), (4, 1, "seq"),
        (6, 0, "sample_rate"), (8, 0, "block_samples"), (9, 4, "block_samples"),
        (10, 1, "initial state"), (13, 1, "reserved"), (3, 2, "missing last block"),
    ):
        verify(reason, ima_decode_stream(_replace(zero, offset, value))[2] == reason)
    verify("truncation", all(ima_decode_stream(zero[:i])[2] for i in range(len(zero))))
    verify("after last", ima_decode_stream(zero + zero)[2] == "trailing bytes")
    first, state = ima_encode_block([11], START, 65535, False)
    last, _ = ima_encode_block([13], state, 0, True)
    verify("wrap and one-sample blocks", ima_decode_stream(first + last, resume=True)
           == ([11, 13], 2, None))
    verify("max block", ima_decode_stream(b"".join(encode_stream([0] * 1024, RATE, 1024)))
           == ([0] * 1024, 1, None))
    print(f"PASS={passed} FAIL={failed}")
    return int(failed != 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify without rewriting fixtures")
    if parser.parse_args().check:
        try:
            raise SystemExit(check())
        except (OSError, ValueError, TypeError, AttributeError, IndexError) as exc:
            print(f"FAIL: {exc}\nPASS=0 FAIL=1")
            raise SystemExit(1)
    generate()
