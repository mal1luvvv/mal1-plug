"""Посэмпловое сравнение двух WAV-экспортов FL Studio без внешних зависимостей."""

import argparse
import math
import struct
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class WaveAudio:
    channels: int
    sample_rate: int
    bits: int
    encoding: int
    data: bytes

    def samples(self):
        if self.encoding == 3:
            code = "<f" if self.bits == 32 else "<d"
        elif self.bits == 16:
            code = "<h"
        elif self.bits == 32:
            code = "<i"
        else:
            for offset in range(0, len(self.data), 3):
                yield int.from_bytes(self.data[offset:offset + 3], "little", signed=True) / 8388608
            return

        scale = 1 if self.encoding == 3 else 1 << (self.bits - 1)
        for (sample,) in struct.iter_unpack(code, self.data):
            yield sample / scale


def read_wav(path):
    raw = path.read_bytes()
    if len(raw) < 12 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"{path.name}: expected RIFF/WAVE")

    riff_end = 8 + struct.unpack_from("<I", raw, 4)[0]
    if riff_end > len(raw):
        raise ValueError(f"{path.name}: truncated RIFF")

    chunks = {}
    offset = 12
    while offset + 8 <= riff_end:
        kind, length = struct.unpack_from("<4sI", raw, offset)
        start = offset + 8
        end = start + length
        if end > riff_end:
            raise ValueError(f"{path.name}: truncated WAV chunk")
        if kind in (b"fmt ", b"data"):
            chunks[kind] = raw[start:end]
        offset = end + length % 2

    fmt = chunks.get(b"fmt ", b"")
    data = chunks.get(b"data", b"")
    if len(fmt) < 16 or not data:
        raise ValueError(f"{path.name}: missing format or audio samples")

    encoding, channels, rate, _, frame_bytes, bits = struct.unpack_from("<HHIIHH", fmt)
    if encoding == 0xFFFE:
        # У расширенного WAV тип PCM/float определяется GUID подформата.
        wave_guid_suffix = bytes.fromhex("000000001000800000aa00389b71")
        if len(fmt) < 40 or fmt[26:40] != wave_guid_suffix:
            raise ValueError(f"{path.name}: unsupported extensible WAV subtype")
        encoding = struct.unpack_from("<H", fmt, 24)[0]

    formats = {1: (16, 24, 32), 3: (32, 64)}
    if bits not in formats.get(encoding, ()):
        raise ValueError(f"{path.name}: expected 16/24/32-bit PCM or 32/64-bit float")
    if channels < 1 or rate < 1 or frame_bytes != channels * (bits // 8) or len(data) % frame_bytes:
        raise ValueError(f"{path.name}: invalid frame alignment or stream metadata")

    return WaveAudio(channels, rate, bits, encoding, data)


def compare_wav(reference_path, processed_path):
    reference = read_wav(reference_path)
    processed = read_wav(processed_path)
    if (reference.channels, reference.sample_rate) != (processed.channels, processed.sample_rate):
        raise ValueError("sample rates or channel counts differ")
    if (reference.bits, reference.encoding) != (processed.bits, processed.encoding):
        raise ValueError("export encodings differ")
    if len(reference.data) != len(processed.data):
        raise ValueError("render lengths differ")

    changed = 0
    first_difference = None
    max_difference = 0.0
    for index, (before, after) in enumerate(zip(reference.samples(), processed.samples(), strict=True)):
        if not math.isfinite(before) or not math.isfinite(after):
            raise ValueError(f"non-finite sample at frame {index // reference.channels}")

        difference = abs(after - before)
        if difference:
            if first_difference is None:
                first_difference = divmod(index, reference.channels)
            changed += 1
            max_difference = max(max_difference, difference)

    sample_count = len(reference.data) // (reference.bits // 8)
    return sample_count, changed, max_difference, first_difference


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="WAV с выключенным слотом")
    parser.add_argument("processed", type=Path, help="WAV с включённым слотом")
    args = parser.parse_args()

    try:
        sample_count, changed, difference, first = compare_wav(args.reference, args.processed)
    except (OSError, ValueError) as error:
        parser.exit(2, f"Cannot compare WAV exports: {error}\n")

    difference_db = 20 * math.log10(difference) if difference else float("-inf")
    print(f"Compared samples: {sample_count}; changed: {changed}; null peak: {difference_db:.2f} dBFS")
    if first is not None:
        frame, channel = first
        print(f"First difference: frame {frame}, channel {channel + 1}")
    return int(changed > 0)


if __name__ == "__main__":
    raise SystemExit(main())
