#!/usr/bin/env python3
"""Writes a short stereo test song (16-bit WAV) for CI smoke tests on machines without the ffmpeg command.

    python3 make_test_song.py <out.wav> [seconds] [rate]

Low, middle and high tones on each side plus a click every second: something for the EQ and the limiter to do.
Only the standard library, so it runs on the Linux, macOS and Windows runners as they come.
"""
import math
import struct
import sys
import wave


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 6.0
    rate = int(sys.argv[3]) if len(sys.argv) > 3 else 44100
    frames = int(seconds * rate)
    out = bytearray()
    for n in range(frames):
        t = n / rate
        click = 0.4 if n % rate == 100 else 0.0
        for c in range(2):
            v = (0.30 * math.sin(2 * math.pi * (55 + 10 * c) * t)
                 + 0.15 * math.sin(2 * math.pi * (1000 + 150 * c) * t)
                 + 0.08 * math.sin(2 * math.pi * (9000 + 500 * c) * t)
                 + click)
            out += struct.pack("<h", max(-32768, min(32767, int(v * 32767))))
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(out))
    print(f"Wrote {seconds:g} s of stereo sound at {rate} Hz to {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
