#!/usr/bin/env python3
"""Rebuild the original, synthesized factory WAVs beside this script."""

import math
import random
import struct
import wave
from pathlib import Path

RATE = 48000


def write_sample(name, duration, signal, peak):
    samples = [signal(frame / RATE) for frame in range(round(duration * RATE))]
    # Taper both edges to avoid clicks from a discontinuity at the file boundary.
    for frame, value in enumerate(samples):
        samples[frame] = value * min(1.0, frame / 12, (len(samples) - 1 - frame) / 96)
    scale = peak * 32767 / max(map(abs, samples))
    pcm = b"".join(struct.pack("<h", round(value * scale)) for value in samples)
    with wave.open(str(Path(__file__).with_name(name + ".wav")), "wb") as file:
        file.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        file.writeframes(pcm)


def oscillator(frequency, time):
    return math.sin(math.tau * frequency * time)


def band_noise(seed, low_hz, high_hz):
    source = random.Random(seed)
    slow = fast = 0.0
    low_alpha = 1 - math.exp(-math.tau * low_hz / RATE)
    high_alpha = 1 - math.exp(-math.tau * high_hz / RATE)

    def next_value():
        nonlocal slow, fast
        white = source.uniform(-1, 1)
        slow += low_alpha * (white - slow)
        fast += high_alpha * (white - fast)
        return fast - slow

    return next_value


def main():
    attack_noise = band_noise(17, 1000, 6200)
    clap_noise = band_noise(23, 720, 2950)
    hat_noise = band_noise(31, 4700, 14500)

    write_sample(
        "kick_attack", 0.026,
        lambda t: 0.55 * attack_noise() * math.exp(-t / 0.0028)
        + 0.45 * oscillator(1350, t) * math.exp(-t / 0.0020),
        0.64,
    )
    write_sample(
        "snare_body", 0.140,
        lambda t: oscillator(188, t) * math.exp(-t / 0.022)
        + 0.48 * oscillator(323, t) * math.exp(-t / 0.011)
        + 0.22 * oscillator(501, t) * math.exp(-t / 0.007),
        0.58,
    )
    write_sample("clap_burst", 0.050, lambda t: clap_noise() * math.exp(-t / 0.008), 0.72)
    write_sample(
        "hat_metal", 0.125,
        lambda t: (hat_noise() + 0.065 * sum(
            oscillator(hz, t) for hz in (5021, 6297, 7441, 9221, 11689)
        )) * math.exp(-t / 0.019),
        0.77,
    )

    # Added later; their own seeds keep the four samples above unchanged.
    rim_noise = band_noise(41, 1800, 9000)
    shaker_noise = band_noise(53, 3600, 13000)

    write_sample(
        "rim_click", 0.060,
        lambda t: 0.35 * rim_noise() * math.exp(-t / 0.0015)
        + oscillator(1710, t) * math.exp(-t / 0.0065)
        + 0.6 * oscillator(487, t) * math.exp(-t / 0.011),
        0.70,
    )
    write_sample(
        "shaker", 0.160,
        lambda t: shaker_noise() * (1 - math.exp(-t / 0.012)) * math.exp(-t / 0.030),
        0.60,
    )


if __name__ == "__main__":
    main()
