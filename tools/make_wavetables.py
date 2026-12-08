#!/usr/bin/env python3
"""Generate Chimera's wavetable bank.

Writes:
  Content/wavetables.bin   the band-limited tables the plugin loads at start-up
  src/wavetable_names.h    the wave names, in the same order, for the parameter menus, then the
                           8 user slots (filled at start-up from Content/user/User1.wav ...)

Every wave here is made from scratch by this script (additive spectra, formant envelopes and
simple time-domain shapes), so the bank is original and may be redistributed with the plugin.

File format (little endian):
  char[4]  "CHWT"
  uint32   version (1)
  uint32   numWaves
  uint32   tableSize (2048)
  uint32   numMips   (11)  mip m keeps harmonics 1 .. min(1023, 1024 >> m)
  int16    data[numWaves][numMips][tableSize]

Usage:  python3 tools/make_wavetables.py            (run from anywhere)
"""

import os
import struct
import sys

import numpy as np

TABLE = 2048
MIPS = 11
OVERSAMPLE = 8                    # time-domain shapes are drawn at TABLE*OVERSAMPLE points
NH = TABLE // 2                   # 1024 harmonic bins
USER_SLOTS = 8                    # "User 1".."User 8": loaded by the plugin from Content/user/
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

n = np.arange(1, NH)              # harmonic numbers 1..1023


# ----------------------------------------------------------------------------- helpers
def additive(amps, phases=None):
    """Spectrum (complex, bins 0..NH) from harmonic amplitudes amps[k] for harmonic k+1 (sine phase)."""
    spec = np.zeros(NH + 1, dtype=complex)
    a = np.zeros(NH - 1)
    amps = np.asarray(amps, dtype=float)[: NH - 1]
    a[: len(amps)] = amps
    ph = np.zeros(NH - 1) if phases is None else np.asarray(phases)[: NH - 1]
    spec[1:NH] = a * np.exp(1j * (ph - np.pi / 2))
    return spec


def from_time(fn):
    """Spectrum of a time-domain shape fn(t), t in [0,1), drawn oversampled."""
    t = np.arange(TABLE * OVERSAMPLE) / (TABLE * OVERSAMPLE)
    x = fn(t)
    X = np.fft.rfft(x) / (TABLE * OVERSAMPLE / 2)
    spec = np.zeros(NH + 1, dtype=complex)
    spec[1:NH] = X[1:NH]
    return spec


def saw_amps(power=1.0):
    return 1.0 / n ** power


def formant_amps(formants, f0=130.0, rolloff=1.0):
    """Saw-like source shaped by a sum of Gaussian formant peaks (Hz, bandwidth, gain)."""
    f = n * f0
    env = np.zeros_like(f, dtype=float)
    for fc, bw, g in formants:
        env += g * np.exp(-0.5 * ((f - fc) / bw) ** 2)
    env += 0.02
    return env / n ** (rolloff * 0.5)


def pulse(width):
    return lambda t: np.where(t < width, 1.0, -1.0) - (2 * width - 1)


def saw_sync(ratio):
    return lambda t: 2.0 * ((t * ratio) % 1.0) - 1.0


def sq_sync(ratio):
    return lambda t: np.where(((t * ratio) % 1.0) < 0.5, 1.0, -1.0)


def fold(gain):
    def f(t):
        x = gain * np.sin(2 * np.pi * t)
        return np.sin(x)                    # sine folder: smooth, rich
    return f


def fm(ratio, index):
    return lambda t: np.sin(2 * np.pi * t + index * np.sin(2 * np.pi * ratio * t))


def crush(levels):
    return lambda t: np.round(np.sin(2 * np.pi * t) * levels) / levels


def pd_saw(amount):
    # Phase distortion: a bent phase read through a cosine.
    def f(t):
        d = 0.5 - 0.49 * amount
        ph = np.where(t < d, 0.5 * t / d, 0.5 + 0.5 * (t - d) / (1 - d))
        return -np.cos(2 * np.pi * ph)
    return f


def pd_reso(mult):
    # Windowed resonant sweep, like a resonant filter "ping" every cycle.
    def f(t):
        return (1.0 - t) * np.sin(2 * np.pi * mult * t)
    return f


def rng_amps(seed, lo=1, hi=200, density=1.0, power=1.0):
    r = np.random.default_rng(seed)
    a = np.zeros(NH - 1)
    for k in range(lo, hi):
        if r.random() < density:
            a[k - 1] = r.random() / k ** power
    return a, r.uniform(0, 2 * np.pi, NH - 1)


# ----------------------------------------------------------------------------- the bank
WAVES = []


def add(name, spec):
    assert len(name) <= 9, name
    WAVES.append((name, spec))


# Basic (8)
add("Sine",     additive([1.0]))
add("Triangle", additive(np.where(n % 2 == 1, (-1.0) ** ((n - 1) // 2) / n ** 2, 0.0)))
add("Saw",      additive(saw_amps()))
add("Square",   additive(np.where(n % 2 == 1, 1.0 / n, 0.0)))
add("Pulse 25", from_time(pulse(0.25)))
add("Pulse 12", from_time(pulse(0.125)))
add("Pulse 6",  from_time(pulse(0.0625)))
add("Soft Saw", additive(saw_amps(1.6)))

# Additive (12)
add("Organ 1",  additive([1, 1, 0.6, 0.8, 0, 0.5, 0, 0.6]))
add("Organ 2",  additive([1, 0.7, 0.9, 0, 0.6, 0, 0, 0.5, 0, 0.3, 0, 0.3, 0, 0, 0, 0.4]))
add("Hollow",   additive(np.where(n % 2 == 1, 1.0 / n ** 1.5, 0.0)))
add("Octaver",  additive(np.where((n == 1) | (n % 2 == 0), 1.0 / n, 0.0)))
add("Bright",   additive(1.0 / n ** 0.6 * (n < 120)))
add("Dark",     additive(1.0 / n ** 2.2))
add("Comb 3",   additive(np.where(n % 3 == 0, 0.0, 1.0 / n)))
add("Comb 5",   additive(np.where(n % 5 == 0, 0.0, 1.0 / n)))
add("Bell",     additive(np.where(np.isin(n, [1, 3, 7, 11, 15, 22, 31]), 1.0 / n ** 0.5, 0.0)))
add("Glass",    additive(np.where(n == 1, 0.6, np.exp(-0.5 * ((n - 10) / 2.0) ** 2) / 2)))
add("Reed",     additive(np.where(n % 2 == 1, 1.0, 0.35) / n * (1 + 2 * np.exp(-0.5 * ((n - 6) / 3.0) ** 2))))
add("Pipe",     additive([1, 0.25, 0.1, 0.05, 0.02]))

# Formant (10)
add("Vowel A",  additive(formant_amps([(800, 90, 1.0), (1150, 100, 0.6), (2900, 140, 0.25)])))
add("Vowel E",  additive(formant_amps([(400, 70, 1.0), (1600, 110, 0.55), (2700, 140, 0.3)])))
add("Vowel I",  additive(formant_amps([(280, 60, 1.0), (2250, 120, 0.5), (3000, 150, 0.35)])))
add("Vowel O",  additive(formant_amps([(450, 70, 1.0), (800, 90, 0.7), (2830, 140, 0.15)])))
add("Vowel U",  additive(formant_amps([(325, 60, 1.0), (700, 80, 0.35), (2530, 140, 0.1)])))
add("Choir",    additive(formant_amps([(650, 100, 1.0), (1000, 120, 0.6), (2850, 160, 0.25)], f0=110)))
add("Throat",   additive(formant_amps([(600, 120, 1.0), (1000, 120, 0.8), (2400, 160, 0.4)], f0=90)))
add("Nasal",    additive(formant_amps([(250, 50, 0.8), (2200, 100, 1.0), (3000, 120, 0.6)])))
add("Air Vox",  additive(formant_amps([(900, 200, 0.6), (2600, 300, 1.0), (4200, 400, 0.6)], rolloff=0.2)))
add("Hum",      additive(formant_amps([(200, 60, 1.0), (500, 120, 0.3)], f0=100, rolloff=2.0)))

# Digital / time-domain (20)
add("Sync 1.5", from_time(saw_sync(1.5)))
add("Sync 2.3", from_time(saw_sync(2.3)))
add("Sync 3.7", from_time(saw_sync(3.7)))
add("Sync 5.1", from_time(saw_sync(5.1)))
add("SqSync 2", from_time(sq_sync(2.5)))
add("Fold 1",   from_time(fold(2.0)))
add("Fold 2",   from_time(fold(4.0)))
add("Fold 3",   from_time(fold(7.5)))
add("FM 1:1",   from_time(fm(1, 1.5)))
add("FM 1:2",   from_time(fm(2, 2.0)))
add("FM 1:3",   from_time(fm(3, 2.5)))
add("FM Hard",  from_time(fm(1, 5.0)))
add("Crush 4",  from_time(crush(2)))
add("Crush 8",  from_time(crush(4)))
add("PD Saw",   from_time(pd_saw(0.8)))
add("PD Reso",  from_time(pd_reso(6)))
add("PD Reso2", from_time(pd_reso(13)))
add("Diode",    from_time(lambda t: np.maximum(np.sin(2 * np.pi * t), 0.0)))
add("Stairs",   from_time(lambda t: np.floor(t * 6) / 2.5 - 1.0))
add("Squash",   from_time(lambda t: np.tanh(5 * np.sin(2 * np.pi * t))))

# Combinations (8)
add("Pulse 40", from_time(pulse(0.40)))
add("Pulse 33", from_time(pulse(0.33)))
add("Saw+Sq",   from_time(lambda t: (2 * t - 1) + 0.7 * np.where(t < 0.5, 1.0, -1.0)))
add("Dbl Saw",  from_time(lambda t: (2 * t - 1) + (2 * ((t + 0.3) % 1.0) - 1)))
add("Saw Oct",  from_time(lambda t: (2 * t - 1) + 0.6 * (2 * ((2 * t) % 1.0) - 1)))
add("Sq Oct",   from_time(lambda t: np.where(t < 0.5, 1.0, -1.0) + 0.6 * np.where((2 * t) % 1.0 < 0.5, 1.0, -1.0)))
add("Exp Saw",  from_time(lambda t: np.exp(-4 * t) * 2 - 1))
add("Tri Sync", from_time(lambda t: 1 - 4 * np.abs(((t * 2.4) % 1.0) - 0.5)))

# Noise-ish (fixed seeds, so the bank is reproducible) (6)
a, p = rng_amps(1, power=1.0)
add("Grit", additive(a, p))
a, p = rng_amps(2, lo=20, hi=300, power=0.3)
a[0] = 0.5
add("Hiss", additive(a, p))
a, p = rng_amps(3, density=0.12, power=0.4)
a[0] = 0.6
add("Metal", additive(a, p))
r = np.random.default_rng(4)
add("Rough", additive(saw_amps() * r.uniform(0.3, 1.0, NH - 1)))
a, p = rng_amps(5, lo=1, hi=40, power=0.8)
add("Cloud", additive(a, p))
add("Buzz",  additive(np.ones(60) / 8))

assert len(WAVES) == 64, len(WAVES)


# ----------------------------------------------------------------------------- render
def render(spec):
    tables = np.zeros((MIPS, TABLE))
    for m in range(MIPS):
        hmax = min(NH - 1, NH >> m)
        s = spec.copy()
        s[hmax + 1:] = 0
        s[0] = 0
        tables[m] = np.fft.irfft(s * (TABLE / 2), TABLE)
    peak = np.max(np.abs(tables))
    return tables * (0.95 / peak if peak > 0 else 1.0)


def main():
    os.makedirs(os.path.join(ROOT, "Content"), exist_ok=True)
    out = os.path.join(ROOT, "Content", "wavetables.bin")
    with open(out, "wb") as f:
        f.write(b"CHWT")
        f.write(struct.pack("<IIII", 1, len(WAVES), TABLE, MIPS))
        for _, spec in WAVES:
            f.write(np.round(render(spec) * 32767).astype("<i2").tobytes())

    hdr = os.path.join(ROOT, "src", "wavetable_names.h")
    with open(hdr, "w") as f:
        f.write("// Generated by tools/make_wavetables.py - do not edit by hand.\n")
        f.write("// Order matches Content/wavetables.bin. Append new waves at the end only:\n")
        f.write("// saved projects store wave choices by index.\n#pragma once\n\n")
        f.write("static const char* const kWaveNames[] = {\n")
        for name, _ in WAVES:
            f.write(f'    "{name}",\n')
        for u in range(1, USER_SLOTS + 1):
            f.write(f'    "User {u}",\n')
        f.write("};\n")
        f.write(f"static constexpr int kNumBuiltinWaves = {len(WAVES)};   // in Content/wavetables.bin\n")
        f.write(f"static constexpr int kNumUserWaves = {USER_SLOTS};      // Content/user/User1.wav ..\n")
        f.write(f"static constexpr int kNumWaveNames = {len(WAVES) + USER_SLOTS};\n")
    print(f"wrote {out} ({os.path.getsize(out)} bytes, {len(WAVES)} waves) and {hdr}")


if __name__ == "__main__":
    sys.exit(main())
