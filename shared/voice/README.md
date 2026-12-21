# Fixed warning voice pack

Short fixed clips for the ELRS Helper phone app. The app plays these from local
resources; it never runs text-to-speech at runtime.

- Format: WAV, 16 kHz, 16-bit PCM, mono (supported natively by Android SoundPool
  and future iOS AVAudioPlayer).
- Files: `raw/<id>.wav`; IDs and default triggers are listed in
  `docs/ble-protocol.md`.
- Generated once with Windows SAPI voice `Microsoft Huihui Desktop` (zh-CN);
  replace any file with a recorded clip of the same name/format to customize.
- These files are the unboosted fixed-clip masters. The copies bundled in
  `android/app/src/main/res/raw/` are produced by
  `tools/audio/build_fixed_clips.py`, which applies the shared +6 dB gain and
  look-ahead limiter from `tools/audio/voice_dsp.py` (peak ceiling 0.985).
