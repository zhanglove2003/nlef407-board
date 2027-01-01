#!/usr/bin/env python3
"""Generate Chinese IMA-ADPCM voice prompts header for WM8978 playback.

Synthesizes 6 short Mandarin prompts via Windows System.Speech (offline),
trims leading/trailing silence, normalizes peak amplitude, encodes to standard
4-bit IMA-ADPCM (low nibble first, high nibble second; predictor=0 and
step_index=0 reset per clip), performs a round-trip decode quality check, and
writes firmware/voice_prompts.h.
"""
from __future__ import annotations

import argparse
import math
import pathlib
import subprocess
import tempfile
import wave

import numpy as np

PROMPTS: list[tuple[str, str, str]] = [
    ("VOICE_BOOT", "boot", "冷链监测仪已启动"),
    ("VOICE_TEMP_ALARM", "temp_alarm", "警告，温度异常"),
    ("VOICE_TILT_ALARM", "tilt_alarm", "警告，箱体倾倒"),
    ("VOICE_IMPACT_ALARM", "impact_alarm", "警告，剧烈撞击"),
    ("VOICE_UNLOCKED", "unlocked", "签收解锁成功"),
    ("VOICE_REARMED", "rearmed", "已重新布防"),
]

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


def synthesize_wavs(out_dir: pathlib.Path, sample_rate: int, rate: int, preferred_voices: list[str]) -> str:
    """Use Windows System.Speech to render all prompts as mono 16-bit PCM WAVs."""
    # Escape strings cleanly for PowerShell single-quoted literals.
    def ps_q(s: str) -> str:
        return "'" + s.replace("'", "''") + "'"

    items_ps = ",\n".join(
        f"  @{{ Name={ps_q(name)}; Text={ps_q(text)} }}" for _, name, text in PROMPTS
    )
    voices_ps = ", ".join(ps_q(v) for v in preferred_voices)
    ps_script = f"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer
$installed = @($synth.GetInstalledVoices() | Where-Object {{ $_.Enabled }} | ForEach-Object {{ $_.VoiceInfo.Name }})
$chosen = $null
foreach ($cand in @({voices_ps})) {{
  if ($installed -contains $cand) {{
    $chosen = $cand
    break
  }}
}}
if (-not $chosen) {{
  $zh = $synth.GetInstalledVoices() | Where-Object {{ $_.Enabled -and $_.VoiceInfo.Culture.Name -like 'zh*' }} | Select-Object -First 1
  if ($zh) {{ $chosen = $zh.VoiceInfo.Name }}
}}
if (-not $chosen) {{ throw 'No enabled zh-CN System.Speech voice found' }}
$synth.SelectVoice($chosen)
$synth.Rate = {rate}
$synth.Volume = 100
$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo({sample_rate}, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$items = @(
{items_ps}
)
foreach ($it in $items) {{
  $path = Join-Path {ps_q(str(out_dir))} ($it.Name + '.wav')
  $synth.SetOutputToWaveFile($path, $fmt)
  $synth.Speak($it.Text)
  $synth.SetOutputToNull()
}}
$synth.Dispose()
Write-Output $chosen
"""
    proc = subprocess.run(
        ["pwsh", "-NoProfile", "-Command", ps_script],
        capture_output=True,
        text=True,
        check=True,
    )
    lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
    return lines[-1] if lines else "unknown"


def read_wav_pcm16(path: pathlib.Path) -> tuple[int, np.ndarray]:
    with wave.open(str(path), "rb") as wf:
        sr = wf.getframerate()
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        if ch != 1 or sw != 2:
            raise ValueError(f"{path}: expected mono 16-bit PCM, got ch={ch} sw={sw}")
        raw = wf.readframes(wf.getnframes())
    return sr, np.frombuffer(raw, dtype="<i2").astype(np.int32)


def trim_and_normalize(samples: np.ndarray, sample_rate: int, target_peak: int = 27850) -> np.ndarray:
    """Trim leading/trailing silence, add soft edge fades, and normalize peak."""
    if samples.size == 0:
        return samples
    # Remove any tiny DC offset before threshold detection.
    x = samples.astype(np.float64)
    x -= np.mean(x)
    abs_x = np.abs(x)
    peak = float(np.max(abs_x))
    if peak < 1.0:
        raise ValueError("Synthesized clip is silent")

    thresh = max(220.0, peak * 0.015)
    nz = np.flatnonzero(abs_x >= thresh)
    if nz.size == 0:
        raise ValueError("No speech energy above silence threshold")

    lead = int(sample_rate * 0.025)
    tail = int(sample_rate * 0.045)
    start = max(0, int(nz[0]) - lead)
    end = min(x.size, int(nz[-1]) + tail + 1)
    y = x[start:end].copy()

    # Soft 5 ms fade-in / 12 ms fade-out to avoid DAC clicks.
    fi = min(int(sample_rate * 0.005), y.size // 4)
    fo = min(int(sample_rate * 0.012), y.size // 4)
    if fi > 1:
        y[:fi] *= np.linspace(0.0, 1.0, fi)
    if fo > 1:
        y[-fo:] *= np.linspace(1.0, 0.0, fo)

    y_peak = float(np.max(np.abs(y)))
    y *= target_peak / y_peak
    out = np.clip(np.rint(y), -32768, 32767).astype(np.int16)
    return out


def ima_adpcm_encode(samples: np.ndarray) -> tuple[bytes, int]:
    """Encode signed 16-bit mono PCM into standard 4-bit IMA-ADPCM.

    Each output byte packs 2 samples: low nibble = even sample, high nibble = odd.
    Predictor and step_index both reset to 0 at the start of every clip.
    """
    pcm = [int(s) for s in samples]
    orig_len = len(pcm)
    if orig_len % 2 == 1:
        pcm.append(0)

    predictor = 0
    step_index = 0
    out = bytearray()

    for i in range(0, len(pcm), 2):
        nibbles = [0, 0]
        for k in range(2):
            sample = pcm[i + k]
            step = IMA_STEP_TABLE[step_index]
            diff = sample - predictor
            code = 0
            if diff < 0:
                code = 8
                diff = -diff
            delta = step >> 3
            if diff >= step:
                code |= 4
                diff -= step
                delta += step
            if diff >= (step >> 1):
                code |= 2
                diff -= step >> 1
                delta += step >> 1
            if diff >= (step >> 2):
                code |= 1
                delta += step >> 2

            if code & 8:
                predictor -= delta
            else:
                predictor += delta
            if predictor > 32767:
                predictor = 32767
            elif predictor < -32768:
                predictor = -32768

            step_index += IMA_INDEX_TABLE[code]
            if step_index < 0:
                step_index = 0
            elif step_index > 88:
                step_index = 88

            nibbles[k] = code & 0x0F
        out.append(nibbles[0] | (nibbles[1] << 4))

    return bytes(out), orig_len


def ima_adpcm_decode(data: bytes, sample_count: int) -> np.ndarray:
    """Exact reference IMA-ADPCM decoder (matches embedded C implementation)."""
    predictor = 0
    step_index = 0
    out = np.empty(sample_count, dtype=np.int16)
    pos = 0
    for b in data:
        for code in (b & 0x0F, (b >> 4) & 0x0F):
            if pos >= sample_count:
                return out
            step = IMA_STEP_TABLE[step_index]
            delta = step >> 3
            if code & 4:
                delta += step
            if code & 2:
                delta += step >> 1
            if code & 1:
                delta += step >> 2
            if code & 8:
                predictor -= delta
            else:
                predictor += delta
            if predictor > 32767:
                predictor = 32767
            elif predictor < -32768:
                predictor = -32768
            step_index += IMA_INDEX_TABLE[code]
            if step_index < 0:
                step_index = 0
            elif step_index > 88:
                step_index = 88
            out[pos] = predictor
            pos += 1
    return out


def format_c_array(name: str, data: bytes, indent: str = "    ", cols: int = 16) -> str:
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), cols):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + cols])
        comma = "," if i + cols < len(data) else ""
        lines.append(f"{indent}{chunk}{comma}")
    lines.append("};")
    return "\n".join(lines)


def write_header(
    out_path: pathlib.Path,
    voice_name: str,
    sample_rate: int,
    clips: list[tuple[str, str, str, bytes, int]],
) -> None:
    total_bytes = sum(len(d) for _, _, _, d, _ in clips)
    parts: list[str] = [
        "/*",
        " * voice_prompts.h — 中文语音播报素材（IMA-ADPCM 4-bit，供 WM8978 播放）",
        " *",
        " * 由 tools/gen_voice_prompts.py 自动生成，请勿手工修改。",
        f" * TTS 引擎：Windows System.Speech（{voice_name}）",
        f" * 音频格式：{sample_rate} Hz 单声道 4-bit 标准 IMA-ADPCM",
        " * 打包约定：每字节 2 个样本，低 4 位为偶样本，高 4 位为奇样本；",
        " *           每段素材开头重置 predictor = 0、step_index = 0。",
        f" * 总大小：{total_bytes} 字节（{total_bytes / 1024:.2f} KiB）",
        " *",
        " * 注意：本文件包含 static const 音频数组，仅应被 voice_drv.c 单一包含！",
        " */",
        "#ifndef VOICE_PROMPTS_H",
        "#define VOICE_PROMPTS_H",
        "",
        "#include <stdint.h>",
        "",
        f"#define VOICE_SAMPLE_RATE        {sample_rate}",
        "#define VOICE_ENCODING_IMA_ADPCM 1",
        "",
        "typedef enum {",
        "    VOICE_BOOT = 0,",
        "    VOICE_TEMP_ALARM,",
        "    VOICE_TILT_ALARM,",
        "    VOICE_IMPACT_ALARM,",
        "    VOICE_UNLOCKED,",
        "    VOICE_REARMED,",
        "    VOICE_COUNT",
        "} voice_id_t;",
        "",
        "typedef struct {",
        "    const char *name;",
        "    const uint8_t *data;",
        "    uint32_t byte_len;",
        "    uint32_t sample_count;",
        "} voice_clip_t;",
        "",
    ]
    for _, name, text, data, sc in clips:
        dur = sc / sample_rate
        parts.append(f"/* {name}: \"{text}\" ({dur:.2f}s, {sc} samples, {len(data)} B) */")
        parts.append(format_c_array(f"k_voice_{name}", data))
        parts.append("")

    parts.append("static const voice_clip_t VOICE_CLIPS[VOICE_COUNT] = {")
    for enum_id, name, _, data, sc in clips:
        parts.append(
            f'    [{enum_id}] = {{ "{name}", k_voice_{name}, {len(data)}u, {sc}u }},'
        )
    parts.append("};")
    parts.append("")
    parts.append("#endif /* VOICE_PROMPTS_H */")
    parts.append("")

    out_path.write_text("\n".join(parts), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--out",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parent.parent / "firmware" / "voice_prompts.h",
    )
    parser.add_argument("--sample-rate", type=int, default=16000)
    parser.add_argument("--rate", type=int, default=1, help="System.Speech rate (-10..10)")
    parser.add_argument("--max-kb", type=float, default=120.0)
    args = parser.parse_args()

    preferred_voices = [
        "Microsoft Yaoyao",
        "Microsoft Huihui",
        "Microsoft Huihui Desktop",
        "Microsoft Kangkang",
    ]

    with tempfile.TemporaryDirectory(prefix="voice_gen_") as td:
        tmp_dir = pathlib.Path(td)
        voice_name = synthesize_wavs(tmp_dir, args.sample_rate, args.rate, preferred_voices)
        print(f"TTS voice: {voice_name} | sample_rate={args.sample_rate} Hz | rate={args.rate}")

        clips: list[tuple[str, str, str, bytes, int]] = []
        total_bytes = 0
        total_sec = 0.0
        for enum_id, name, text in PROMPTS:
            sr, raw = read_wav_pcm16(tmp_dir / f"{name}.wav")
            if sr != args.sample_rate:
                raise RuntimeError(f"Expected {args.sample_rate} Hz, got {sr} Hz")
            norm = trim_and_normalize(raw, sr)
            adpcm, sc = ima_adpcm_encode(norm)
            dec = ima_adpcm_decode(adpcm, sc)

            orig_f = norm.astype(np.float64)
            dec_f = dec.astype(np.float64)
            err = orig_f - dec_f
            rms_orig = math.sqrt(float(np.mean(orig_f * orig_f)))
            rms_dec = math.sqrt(float(np.mean(dec_f * dec_f)))
            rms_err = math.sqrt(float(np.mean(err * err)))
            snr_db = 20.0 * math.log10(rms_orig / max(rms_err, 1e-9))
            peak_dec = int(np.max(np.abs(dec)))
            clipped = int(np.sum((dec == 32767) | (dec == -32768)))
            dur = sc / sr

            total_bytes += len(adpcm)
            total_sec += dur
            print(
                f"  {enum_id:18s} {dur:4.2f}s | {len(adpcm):6d} B | "
                f"rms={rms_dec:6.0f} ({20*math.log10(rms_dec/32768):5.1f} dBFS) | "
                f"peak={peak_dec:5d} | snr={snr_db:4.1f} dB | clip={clipped}"
            )
            clips.append((enum_id, name, text, adpcm, sc))

        total_kb = total_bytes / 1024.0
        print(f"TOTAL: {total_sec:.2f}s | {total_bytes} B ({total_kb:.2f} KiB) | limit={args.max_kb:.1f} KiB")
        if total_kb > args.max_kb:
            raise SystemExit(f"ERROR: total size {total_kb:.2f} KiB exceeds limit {args.max_kb:.1f} KiB")

        write_header(args.out, voice_name, args.sample_rate, clips)
        print(f"WROTE: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
