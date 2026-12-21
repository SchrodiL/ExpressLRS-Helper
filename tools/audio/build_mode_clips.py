#!/usr/bin/env python3
"""Build per-mode on/off announcement WAV clips from the EdgeTX SD-card sound packs.

Source: https://github.com/EdgeTX/edgetx-sdcard-sounds (GPL-2.0), release v2.12.3
        cn.zip and en.zip. Clips are 16 kHz / mono / 16-bit PCM.

Usage:
    python -I build_mode_clips.py --en-zip en.zip --cn-zip cn.zip \
        --out android/app/src/main/res/raw
"""

import argparse
import io
import os
import sys
import wave
import zipfile

# key -> ("compose", base) builds the mode-only clip from <base> and the on/off
# clips as "<base> ... on/off"; key -> ("direct", on_clip, off_clip) uses
# already-combined EdgeTX clips. Mode-only clips for direct modes come from
# DIRECT_MODE_ONLY below (same name in the SOURCE pack root unless a path is
# given, e.g. "SCRIPTS/YAAPU/turtle").
MODES = {
    "arm": ("direct", "armed", "disarm"),
    "angle": ("compose", "angmod"),
    "horizon": ("compose", "hznmod"),
    "acro": ("compose", "acrmod"),
    "airmode": ("compose", "airmod"),
    "althold": ("compose", "althld"),
    "nav_althold": ("compose", "navalh"),
    "poshold": ("compose", "poshld"),
    "nav_poshold": ("compose", "navpos"),
    "rth": ("compose", "rth"),
    "nav_rth": ("compose", "navrth"),
    "waypoint": ("compose", "waypnt"),
    "nav_wp": ("compose", "navwp"),
    "nav_cruise": ("compose", "navcrs"),
    "cruise": ("compose", "cruise"),
    "course_hold": ("compose", "crshld"),
    "nav_course_hold": ("compose", "navcsh"),
    "manual": ("compose", "manmod"),
    "launch": ("compose", "lncmod"),
    "turtle": ("direct", "turton", "turtof"),
    "flip": ("compose", "flip"),
    "stabilize": ("compose", "stabmo"),
    "level": ("compose", "lvlmod"),
    "normal": ("compose", "normod"),
    "heading_hold": ("compose", "headlo"),
    "landing": ("compose", "landin"),
    # EdgeTX packs have no bare "prearm" clip; preact.wav speaks "pre-arm
    # active"/"激活预解锁". Use it for mode-only and the on transition, and
    # the pack's off.wav for leaving PREARM.
    "prearm": ("direct", "preact", "off"),
}

DIRECT_MODE_ONLY = {
    "arm": {"en": "armed", "zh": "armed"},
    "turtle": {"en": "SCRIPTS/YAAPU/turtle", "zh": "crfact"},
    "prearm": {"en": "preact", "zh": "preact"},
}

GAP_MS = 80
RATE = 16000
CHANNELS = 1
SAMPLE_WIDTH = 2


def read_wav(zf, member):
    try:
        raw = zf.read(member)
    except KeyError:
        raise SystemExit(f"missing {member}")
    with wave.open(io.BytesIO(raw), "rb") as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (
            CHANNELS,
            SAMPLE_WIDTH,
            RATE,
        ):
            raise SystemExit(
                f"unexpected format in {member}: "
                f"{w.getnchannels()}ch {w.getsampwidth() * 8}bit {w.getframerate()}Hz"
            )
        return w.readframes(w.getnframes())


def write_wav(path, frames):
    with wave.open(path, "wb") as w:
        w.setnchannels(CHANNELS)
        w.setsampwidth(SAMPLE_WIDTH)
        w.setframerate(RATE)
        w.writeframes(frames)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--en-zip", required=True)
    ap.add_argument("--cn-zip", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    packs = {
        "en": (zipfile.ZipFile(args.en_zip), "SOUNDS/en"),
        "zh": (zipfile.ZipFile(args.cn_zip), "SOUNDS/cn"),
    }
    os.makedirs(args.out, exist_ok=True)
    gap = b"\x00\x00" * (RATE * GAP_MS // 1000)
    written = 0
    direct_keys = {key for key, spec in MODES.items() if spec[0] == "direct"}
    if set(DIRECT_MODE_ONLY) != direct_keys:
        raise SystemExit("DIRECT_MODE_ONLY must match the direct modes in MODES")

    for lang, (zf, prefix) in packs.items():
        cache = {}

        def clip(name):
            if name not in cache:
                cache[name] = read_wav(zf, f"{prefix}/{name}.wav")
            return cache[name]

        on_word = clip("on")
        off_word = clip("off")
        # Generic fallback for FC mode names that are not in the catalog.
        write_wav(os.path.join(args.out, f"mode_{lang}_on.wav"), on_word)
        written += 2
        write_wav(os.path.join(args.out, f"mode_{lang}_off.wav"), off_word)

        for key, spec in MODES.items():
            if spec[0] == "direct":
                frames_mode = clip(DIRECT_MODE_ONLY[key][lang])
                frames_on = clip(spec[1])
                frames_off = clip(spec[2])
            else:
                base_pcm = clip(spec[1])
                frames_mode = base_pcm
                frames_on = base_pcm + gap + on_word
                frames_off = base_pcm + gap + off_word
            write_wav(os.path.join(args.out, f"mode_{lang}_{key}.wav"), frames_mode)
            write_wav(os.path.join(args.out, f"mode_{lang}_{key}_on.wav"), frames_on)
            write_wav(os.path.join(args.out, f"mode_{lang}_{key}_off.wav"), frames_off)
            written += 3

    print(f"wrote {written} clips to {args.out}")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
