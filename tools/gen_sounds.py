#!/usr/bin/env python3
"""Compose Panes 95's built-in startup and shutdown sounds.

Original ambient pieces in a 90s-desktop mood: a slow-swelling pad chord, shimmering
bell arpeggios and a soft reverb tail. Writes 16-bit mono 22050 Hz little-endian PCM
to data/startup.bin and data/shutdown.bin (embedded into the app by the Makefile), and
.wav copies to tools/out/ for listening.

    python3 tools/gen_sounds.py
"""
import os
import struct
import wave

import numpy as np

RATE = 22050
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rng = np.random.default_rng(1995)


def hz(note):
    """MIDI note number to frequency."""
    return 440.0 * 2 ** ((note - 69) / 12)


def env_adsr(n, a, d, s, r, hold):
    t = np.arange(n) / RATE
    e = np.zeros(n)
    e = np.where(t < a, t / a, e)
    dd = (t >= a) & (t < a + d)
    e = np.where(dd, 1 - (1 - s) * (t - a) / d, e)
    e = np.where((t >= a + d) & (t < hold), s, e)
    rr = t >= hold
    e = np.where(rr, s * np.exp(-(t - hold) / r), e)
    return e


def pad_voice(freq, dur, start, total, a=0.9, rel=1.2, amp=1.0):
    n = int(dur * RATE)
    t = np.arange(n) / RATE
    v = np.zeros(n)
    for det in (-0.35, 0.0, 0.4):  # detuned chorus
        f = freq * 2 ** (det / 1200 * 12)
        ph = rng.uniform(0, 2 * np.pi)
        v += np.sin(2 * np.pi * f * t + ph)
        v += 0.25 * np.sin(2 * np.pi * 2 * f * t + ph) * np.exp(-t * 0.6)
    v *= env_adsr(n, a, 0.6, 0.8, rel, max(a + 0.6, dur - rel * 2)) * amp / 3
    out = np.zeros(total)
    s = int(start * RATE)
    out[s:s + n] += v[: max(0, min(n, total - s))]
    return out


def bell(freq, start, total, amp=1.0, decay=2.2):
    n = int(2.8 * RATE)
    t = np.arange(n) / RATE
    v = (np.sin(2 * np.pi * freq * t)
         + 0.45 * np.sin(2 * np.pi * freq * 2.0 * t) * np.exp(-t * 3)
         + 0.25 * np.sin(2 * np.pi * freq * 3.01 * t) * np.exp(-t * 5)
         + 0.12 * np.sin(2 * np.pi * freq * 4.2 * t) * np.exp(-t * 8))
    v *= np.exp(-t * decay) * np.minimum(1, t / 0.004) * amp
    out = np.zeros(total)
    s = int(start * RATE)
    m = max(0, min(n, total - s))
    out[s:s + m] += v[:m]
    return out


def reverb(x, mix=0.35):
    """Small Schroeder reverb: 4 parallel combs into 2 allpasses."""
    def comb(sig, d, g):
        y = np.copy(sig)
        for i in range(d, len(y)):
            y[i] += g * y[i - d]
        return y

    def allpass(sig, d, g):
        y = np.zeros_like(sig)
        for i in range(len(sig)):
            xd = sig[i - d] if i >= d else 0.0
            yd = y[i - d] if i >= d else 0.0
            y[i] = -g * sig[i] + xd + g * yd
        return y

    wet = sum(comb(x, d, g) for d, g in ((1117, 0.80), (1277, 0.79), (1423, 0.77), (1601, 0.76))) / 4
    wet = allpass(allpass(wet, 225, 0.6), 556, 0.6)
    return (1 - mix) * x + mix * wet


def finish(x, fade=0.6):
    n = int(fade * RATE)
    x[-n:] *= np.linspace(1, 0, n) ** 2
    x /= np.max(np.abs(x)) + 1e-9
    return (x * 0.85 * 32767).astype("<i2")


def startup():
    dur = 6.5
    total = int(dur * RATE)
    x = np.zeros(total)
    # pad: Dbmaj9 swelling into Abmaj9 (voiced warm and low)
    for n in (49, 56, 60, 63, 65):        # Db2 Ab2 C3 Eb3 F3
        x += pad_voice(hz(n), 3.2, 0.0, total, a=1.1, rel=0.5, amp=0.55)
    for n in (44, 51, 55, 58, 60, 63):    # Ab1 Eb2 G2 Bb2 C3 Eb3
        x += pad_voice(hz(n + 12), 4.0, 2.4, total, a=0.6, rel=0.9, amp=0.6)
    # shimmering bells: rising pentatonic figure, then a sparkle on top
    pent = [68, 70, 72, 75, 77, 80, 82, 84, 87]
    t = 0.35
    for i, n in enumerate(pent):
        x += bell(hz(n), t, total, amp=0.22 + 0.02 * i)
        t += 0.17 + 0.03 * np.sin(i)
    for t0, n in ((2.55, 84), (2.75, 87), (2.95, 92), (3.3, 89), (3.7, 87), (4.2, 84)):
        x += bell(hz(n), t0, total, amp=0.18, decay=1.6)
    # a deep, soft tonic swell under the arrival chord
    x += pad_voice(hz(32), 3.6, 2.5, total, a=0.8, rel=1.0, amp=0.5)
    return finish(reverb(x, 0.4))


def shutdown():
    dur = 3.4
    total = int(dur * RATE)
    x = np.zeros(total)
    for n in (56, 60, 63, 67):            # Abmaj7 pad
        x += pad_voice(hz(n), 2.6, 0.0, total, a=0.25, rel=0.6, amp=0.5)
    for i, n in enumerate((87, 84, 80, 75, 72, 68)):  # gentle falling chimes
        x += bell(hz(n), 0.05 + i * 0.22, total, amp=0.3, decay=2.6)
    x += pad_voice(hz(44), 2.8, 0.4, total, a=0.5, rel=0.8, amp=0.45)
    return finish(reverb(x, 0.4), fade=0.9)


def write(name, pcm):
    os.makedirs(os.path.join(ROOT, "data"), exist_ok=True)
    with open(os.path.join(ROOT, "data", name + ".bin"), "wb") as f:
        f.write(pcm.tobytes())
    outdir = os.path.join(ROOT, "tools", "out")
    os.makedirs(outdir, exist_ok=True)
    with wave.open(os.path.join(outdir, name + ".wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())
    print(f"{name}: {len(pcm) / RATE:.2f}s, {len(pcm) * 2} bytes")


if __name__ == "__main__":
    write("startup", startup())
    write("shutdown", shutdown())
