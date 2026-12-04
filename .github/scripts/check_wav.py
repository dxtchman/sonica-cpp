#!/usr/bin/env python3
"""Checks a WAV file that sonica-play wrote: the right length and rate, real sound in it, no NaN, no wild peaks.

    python3 check_wav.py <file.wav> <expected seconds> [expected rate]

sonica-play writes 32-bit float WAVs, which Python's wave module can't read, so the chunks are read by hand.
"""
import array
import math
import struct
import sys


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    path, want_s = sys.argv[1], float(sys.argv[2])
    want_rate = int(sys.argv[3]) if len(sys.argv) > 3 else None
    data = open(path, "rb").read()
    if data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        print(f"FAIL {path}: not a WAV file")
        return 1
    fmt = None
    samples = None
    pos = 12
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE and len(body) >= 26:  # WAVE_FORMAT_EXTENSIBLE: the real format is in the subformat
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            samples = body
        pos += 8 + size + (size & 1)
    if fmt is None or samples is None:
        print(f"FAIL {path}: no fmt or data chunk")
        return 1
    tag, ch, rate, bits = fmt
    frames = len(samples) // (ch * bits // 8)
    seconds = frames / rate
    if tag == 3 and bits == 32:
        values = array.array("f")
        values.frombytes(samples[: len(samples) // 4 * 4])
    elif tag == 1 and bits == 16:
        values = [v / 32768.0 for v in array.array("h", samples[: len(samples) // 2 * 2])]
    else:
        print(f"FAIL {path}: unexpected format tag {tag}, {bits} bits")
        return 1
    bad = sum(1 for v in values if not math.isfinite(v))
    peak = max((abs(v) for v in values if math.isfinite(v)), default=0.0)
    rms = math.sqrt(sum(v * v for v in values if math.isfinite(v)) / max(1, len(values)))
    print(f"{path}: {ch} channels, {rate} Hz, {bits}-bit {'float' if tag == 3 else 'PCM'}, "
          f"{seconds:.3f} s, peak {peak:.4f}, rms {rms:.4f}")
    problems = []
    if want_rate is not None and rate != want_rate:
        problems.append(f"rate {rate}, expected {want_rate}")
    if abs(seconds - want_s) > 0.1:
        problems.append(f"{seconds:.3f} s long, expected {want_s:g} s")
    if bad:
        problems.append(f"{bad} samples are NaN or infinite")
    if rms < 0.01:
        problems.append("it is (nearly) silent")
    if peak > 1.5:
        problems.append(f"peak {peak:.3f} is far above full scale")
    for p in problems:
        print(f"FAIL {path}: {p}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
