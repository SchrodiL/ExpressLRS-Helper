# FC mode announcement clips

The 298 WAV files `android/app/src/main/res/raw/mode_{zh,en}_*.wav` are built
offline from the official EdgeTX SD-card sound packs:

- Source: https://github.com/EdgeTX/edgetx-sdcard-sounds
- Release: `v2.12.3` assets `en.zip` and `cn.zip` (`SOUNDS/en`, `SOUNDS/cn`)
- License: GPL-2.0 (the EdgeTX sound packs)
- Format: 16 kHz mono 16-bit PCM WAV (same format as the fixed alert clips in
  `res/raw/`)

There are 49 modes plus generic on/off. Every mode has three files per language:
`mode_<lang>_<key>.wav` (mode name only, no on/off suffix),
`mode_<lang>_<key>_on.wav` and `mode_<lang>_<key>_off.wav`; total
`49 x 3 x 2 + 2 x 2 = 298` files. `build_mode_clips.py` uses each mode's base
clip directly for the mode-only file, and concatenates the base clip, an 80 ms
silence gap and the pack's `on`/`off` clip for the on/off files. ARM is the
exception: its on/off clips are `armed`/`disarm` and its mode-only clip is
`armed`. TURTLE uses `turton`/`turtof` for on/off, with mode-only `turtle`
(`SCRIPTS/YAAPU/turtle` in the English pack) and `crfact` (中文“反乌龟模式”) in
the Chinese pack. PREARM has no bare clip in the EdgeTX packs, so all three
files use `preact.wav` ("pre-arm active" / “激活预解锁”) for mode-only and on,
and the pack's `off.wav` for off. The generic fallback clips are the pack's
bare `on`/`off` clips. No audio is generated with TTS.

The 22 additional Betaflight/INAV modes not covered by the original 27-mode
catalog are generated from `EXTRA_MODES` in `build_mode_clips.py`: `osd_off`,
`telemetry`, `beeper`, `blackbox`, `blackbox_erase`, `failsafe`, `headfree`,
`headadj`, `home_reset`, `auto_tune`, `fpv_angle_mix`, `lights`, `leds_off`,
`gps_rescue`, `brake`, `pit_mode`, `loiter`, `servo_autotrim`,
`auto_level_trim`, `stick_commands_disable`, `soaring`, `mission`. Each uses a
direct EdgeTX on/off clip or a concatenated mode base + on/off clip. When the
Chinese pack has no matching source phrase for one of these modes, the Chinese
files reuse the whole English sequence so every catalog choice still has audio.

## Loudness boost (+6 dB with limiter)

All WAVs written to `android/app/src/main/res/raw/` (the 10 fixed alert clips
and all 298 mode clips) go through `voice_dsp.boost_pcm16`: +6 dB (2x linear
gain) followed by a 4 ms look-ahead peak limiter with a 0.985 full-scale
ceiling (peak sample 32275). This doubles perceived playback level as far as
the speech peaks allow at SoundPool's maximum volume (1.0) without clipping.
The fixed warning masters in `shared/voice/raw/` stay unboosted; the Android
copies are generated from them:

```bash
python -I tools/audio/build_fixed_clips.py \
  --src shared/voice/raw --out android/app/src/main/res/raw
```

Regenerate mode clips:

```bash
python -I tools/audio/build_mode_clips.py \
  --en-zip /path/to/en.zip --cn-zip /path/to/cn.zip \
  --out android/app/src/main/res/raw
```

The catalog of clip IDs, labels and FC box-name aliases lives in
`android/app/src/main/java/com/elrshelper/remote/voice/ModeVoiceCatalog.kt`.
