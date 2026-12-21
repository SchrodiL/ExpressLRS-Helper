# FC mode announcement clips

The 166 WAV files `android/app/src/main/res/raw/mode_{zh,en}_*.wav` are built
offline from the official EdgeTX SD-card sound packs:

- Source: https://github.com/EdgeTX/edgetx-sdcard-sounds
- Release: `v2.12.3` assets `en.zip` and `cn.zip` (`SOUNDS/en`, `SOUNDS/cn`)
- License: GPL-2.0 (the EdgeTX sound packs)
- Format: 16 kHz mono 16-bit PCM WAV (same format as the fixed alert clips in
  `res/raw/`)

There are 27 modes plus generic on/off; every mode has three files per language: `mode_<lang>_<key>.wav` (mode name
only, no on/off suffix), `mode_<lang>_<key>_on.wav` and
`mode_<lang>_<key>_off.wav`. `build_mode_clips.py` uses each mode's base clip
directly for the mode-only file, and concatenates the base clip, an 80 ms
silence gap and the pack's `on`/`off` clip for the on/off files. ARM is the
exception: its on/off clips are `armed`/`disarm` and its mode-only clip is
`armed`. TURTLE uses `turton`/`turtof` for on/off, with mode-only `turtle`
(`SCRIPTS/YAAPU/turtle` in the English pack) and `crfact` (中文“反乌龟模式”) in
the Chinese pack. PREARM has no bare clip in the EdgeTX packs, so all three
files use `preact.wav` ("pre-arm active" / “激活预解锁”) for mode-only and on,
and the pack's `off.wav` for off. The generic fallback clips are the pack's
bare `on`/`off` clips. No audio is generated with TTS.

Regenerate:

```bash
python -I tools/audio/build_mode_clips.py \
  --en-zip /path/to/en.zip --cn-zip /path/to/cn.zip \
  --out android/app/src/main/res/raw
```

The catalog of clip IDs, labels and FC box-name aliases lives in
`android/app/src/main/java/com/elrshelper/remote/voice/ModeVoiceCatalog.kt`.
