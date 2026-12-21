"""Small pure-Python DSP helpers for the bundled 16 kHz mono 16-bit WAV clips.

The app plays clips at the SoundPool maximum gain (1.0), so loudness is raised
offline. Each clip gets a +6 dB (2x) gain stage followed by a 4 ms look-ahead
peak limiter that keeps samples below the ceiling without hard clipping.
"""

import array
from collections import deque

SAMPLE_RATE = 16000
GAIN = 2.0
CEILING = 0.985  # about -0.13 dBFS of the 16-bit full scale
LOOKAHEAD_MS = 4.0


def boost_pcm16(
    frames,
    gain=GAIN,
    ceiling=CEILING,
    lookahead_ms=LOOKAHEAD_MS,
    rate=SAMPLE_RATE,
):
    """Return 16-bit mono PCM frames with `gain` applied and peaks limited."""
    if len(frames) % 2:
        raise ValueError("16-bit PCM byte count must be even")
    n = len(frames) // 2
    if n == 0:
        return bytes(frames)

    samples = array.array("h")
    samples.frombytes(frames)
    ceiling_sample = 32767.0 * ceiling

    # Per-sample gain that would keep the boosted signal under the ceiling.
    target = [1.0] * n
    for i, s in enumerate(samples):
        magnitude = abs(s) * gain
        if magnitude > ceiling_sample:
            target[i] = ceiling_sample / magnitude

    # Sliding minimum over the look-ahead window [i, i + L] so the limiter can
    # start reducing gain before a peak arrives.
    lookahead = max(1, int(round(rate * lookahead_ms / 1000.0)))
    window_min = [1.0] * n
    candidates = deque()
    next_index = 0
    for i in range(n):
        hi = min(n - 1, i + lookahead)
        while next_index <= hi:
            value = target[next_index]
            while candidates and target[candidates[-1]] >= value:
                candidates.pop()
            candidates.append(next_index)
            next_index += 1
        while candidates[0] < i:
            candidates.popleft()
        window_min[i] = target[candidates[0]]

    # A moving average of the look-ahead minimum gives smooth attack/release
    # ramps while still never exceeding the required gain at any sample.
    width = lookahead + 1
    running = 0.0
    out = array.array("h")
    limit = int(round(ceiling_sample))
    for i, s in enumerate(samples):
        running += window_min[i]
        if i - width >= 0:
            running -= window_min[i - width]
        gain_now = running / min(width, i + 1)
        value = int(round(s * gain * gain_now))
        if value > limit:
            value = limit
        elif value < -limit:
            value = -limit
        out.append(value)
    return out.tobytes()
