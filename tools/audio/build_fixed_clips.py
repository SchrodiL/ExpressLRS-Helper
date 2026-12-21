#!/usr/bin/env python3
"""Build the 10 fixed alert/config WAVs for the Android app from the sources.

Reads 16 kHz / mono / 16-bit PCM WAVs from shared/voice/raw, applies the same
+6 dB gain + look-ahead limiter as the FC mode clips, and writes them to
android/app/src/main/res/raw. The shared/voice/raw files stay untouched as
the original source assets.

Usage:
    python -I build_fixed_clips.py [--src shared/voice/raw] \
        [--out android/app/src/main/res/raw]
"""

import argparse
import os
import sys
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from voice_dsp import boost_pcm16

RATE = 16000
CHANNELS = 1
SAMPLE_WIDTH = 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default="shared/voice/raw")
    ap.add_argument("--out", default="android/app/src/main/res/raw")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    names = sorted(
        n for n in os.listdir(args.src)
        if n.lower().endswith(".wav") and os.path.isfile(os.path.join(args.src, n))
    )
    if not names:
        raise SystemExit(f"no WAV files in {args.src}")
    for name in names:
        src = os.path.join(args.src, name)
        with wave.open(src, "rb") as w:
            if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (
                CHANNELS,
                SAMPLE_WIDTH,
                RATE,
            ):
                raise SystemExit(f"unexpected format in {src}")
            frames = w.readframes(w.getnframes())
        boosted = boost_pcm16(frames)
        dst = os.path.join(args.out, name)
        with wave.open(dst, "wb") as w:
            w.setnchannels(CHANNELS)
            w.setsampwidth(SAMPLE_WIDTH)
            w.setframerate(RATE)
            w.writeframes(boosted)
    print(f"wrote {len(names)} clips to {args.out}")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
