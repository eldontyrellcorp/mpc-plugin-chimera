#!/usr/bin/env python3
"""make_presets.py - Chimera's 100 programs.

    python3 tools/make_presets.py          (after a native build: it reads build/params.json)

Writes src/presets_gen.h: for each program, (parameter name, plain value) pairs applied on top of the
defaults. Choices are written by name here and turned into indices from build/params.json and
src/wavetable_names.h, so a typo fails loudly.

Levels: if build/levels.json exists (written by tests/preset_render with --levels), each program's
Volume is corrected towards a common loudness and away from clipping. tests/balance.sh runs
build → render → regenerate → rebuild.

Every program uses the same macro layout (mod slots 9-16), like a performance page:
  Macro 1 Bright   Macro 2 Wave    Macro 3 Character   Macro 4 Resonance/Drive
  Macro 5 Motion   Macro 6 FX      Macro 7 Delay       Macro 8 Reverb
Slots 1-8 are each program's own modulation.

Categories (2-letter prefix in the name): BA bass, LD lead, PD pad, KY keys, PL pluck, BL bell,
AR arp, ST strings/brass, OR organ, VX vox, FX effects/drones, PC percussion.
"""

import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# ------------------------------------------------------------------------------ parameter catalogue
params = json.load(open(os.path.join(ROOT, "build", "params.json")))["params"]
BY_NAME = {p["name"]: p for p in params if p["name"]}
assert len(BY_NAME) == len(params), "parameter names must be unique"
WAVES = re.findall(r'^\s+"([^"]+)",', open(os.path.join(ROOT, "src", "wavetable_names.h")).read(), re.M)
assert len(WAVES) == 72, len(WAVES)


def choices(name):
    if re.match(r"O[123] Wave", name):
        return WAVES
    return BY_NAME[name]["choices"]


def plain(name, value):
    if name not in BY_NAME:
        raise SystemExit("unknown parameter %r" % name)
    if isinstance(value, str):
        ch = choices(name)
        if value not in ch:
            raise SystemExit("%s: %r is not one of %r" % (name, value, ch))
        return float(ch.index(value))
    if isinstance(value, bool):
        return 1.0 if value else 0.0
    return float(value)


# ------------------------------------------------------------------------------ patch builder
class Patch:
    def __init__(self, name):
        assert len(name) <= 16, name
        self.name = name
        self.v = {}
        self.slot = 0

    def set(self, **kw):
        for k, val in kw.items():
            self.v[k.replace("_", " ")] = val
        return self

    def __setitem__(self, k, val):
        self.v[k] = val

    # -- oscillators
    def osc(self, n, waves, scan=None, coarse=None, fine=None, level=None, route=None):
        if isinstance(waves, str):
            waves = [waves]
        for i, w in enumerate(waves):
            self["O%d Wave %d" % (n, i + 1)] = w
        self["O%d Slots" % n] = len(waves)
        if scan is not None: self["O%d Scan" % n] = scan
        if coarse is not None: self["O%d Coarse" % n] = coarse
        if fine is not None: self["O%d Fine" % n] = fine
        if level is not None: self["O%d Level" % n] = level
        if route is not None: self["O%d Route" % n] = route
        return self

    def osc3(self, wave, coarse=None, fine=None, level=None, route=None):
        self["O3 Wave"] = wave
        if coarse is not None: self["O3 Coarse"] = coarse
        if fine is not None: self["O3 Fine"] = fine
        if level is not None: self["O3 Level"] = level
        if route is not None: self["O3 Route"] = route
        return self

    def ring(self, level, route=None):
        self["Ring Level"] = level
        if route is not None: self["Ring Route"] = route
        return self

    def noise(self, level, kind="White", route=None):
        self["Noise Level"] = level
        self["Noise Type"] = kind
        if route is not None: self["Noise Route"] = route
        return self

    def mut(self, n, mode, depth, ratio=None, src=None, wet=None):
        self["M%d Mode" % n] = mode
        self["M%d Depth" % n] = depth
        if ratio is not None: self["M%d Ratio" % n] = ratio
        if src is not None: self["M%d Source" % n] = src
        if wet is not None: self["M%d Wet" % n] = wet
        return self

    # -- filters
    def f1(self, kind, cut, res=0, drive=0, env=0, key=0):
        self.set(F1_Type=kind, F1_Cutoff=cut, F1_Reso=res, F1_Drive=drive, F1_Env=env, F1_Key=key)
        return self

    def f2(self, morph, cut, res=0, env=0, key=0, routing="Serial"):
        self.set(F2_Morph=morph, F2_Cutoff=cut, F2_Reso=res, F2_Env=env, F2_Key=key, Routing=routing)
        return self

    # -- envelopes
    def env(self, n, a, d, s, r, delay=None, hold=None, curve=None, loop=None):
        pre = {1: "Amp", 2: "Env2", 3: "Env3", 4: "Env4"}[n]
        if n == 1:
            self.set(**{"Amp Attack": a, "Amp Decay": d, "Amp Sustain": s, "Amp Release": r})
        else:
            self.set(**{pre + " Attack": a, pre + " Decay": d, pre + " Sust": s, pre + " Rel": r})
        if delay is not None: self[pre + " Delay"] = delay
        if hold is not None: self[pre + " Hold"] = hold
        if curve is not None: self[pre + " Curve"] = curve
        if loop is not None: self[pre + " Loop"] = loop
        return self

    def amp(self, a, d, s, r, vel=None, **kw):
        if vel is not None: self["Amp Vel"] = vel
        return self.env(1, a, d, s, r, **kw)

    def lfo(self, n, shape, rate=None, sync=None, trig=None):
        self["LFO%d Shape" % n] = shape
        if rate is not None: self["LFO%d Rate" % n] = rate
        self["LFO%d Sync" % n] = sync or "Free"
        if trig is not None: self["LFO%d Trig" % n] = trig
        return self

    # -- modulation: program slots 1-8, macro slots 9-16
    def mod(self, src, dst, amt):
        self.slot += 1
        assert self.slot <= 8, (self.name, "more than 8 program mod slots")
        self["Mod%d Src" % self.slot] = src
        self["Mod%d Dest" % self.slot] = dst
        self["Mod%d Amt" % self.slot] = amt
        return self

    def macros(self, bright=("F1 Cutoff", 45), wave=("O1 Scan", 100), char=("M1 Depth", 60),
               reso=("F1 Reso", 45), motion=("LFO1 Rate", 50), fx=("PreFX Mix", 60),
               delay=("Dly Mix", 50), reverb=("Rev Mix", 50), values=None):
        for i, (dst, amt) in enumerate((bright, wave, char, reso, motion, fx, delay, reverb)):
            s = 9 + i
            self["Mod%d Src" % s] = "Macro %d" % (i + 1)
            self["Mod%d Dest" % s] = dst
            self["Mod%d Amt" % s] = amt
        for i, val in enumerate(values or []):
            self["Macro %d" % (i + 1)] = val
        return self

    # -- voice and effects
    def voice(self, mode="Poly", glide=None, voices=None, spread=None, bend=None, hq=None):
        self["Voice Mode"] = mode
        if glide is not None: self["Glide"] = glide
        if voices is not None: self["Voices"] = voices
        if spread is not None: self["Spread"] = spread
        if bend is not None: self["Bend Range"] = bend
        if hq is not None: self["HQ Osc"] = hq
        return self

    def pre(self, kind, rate=0.8, depth=50, amount=0, tone=50, mix=50):
        self.set(PreFX_Type=kind, PreFX_Rate=rate, PreFX_Depth=depth, PreFX_Amount=amount, PreFX_Tone=tone, PreFX_Mix=mix)
        return self

    def post(self, kind, rate=0.8, depth=50, amount=0, tone=50, mix=50):
        self.set(PostFX_Type=kind, PostFX_Rate=rate, PostFX_Depth=depth, PostFX_Amount=amount, PostFX_Tone=tone, PostFX_Mix=mix)
        return self

    def delay(self, kind="Stereo", sync="1/8.", fb=35, tone=60, mix=25, time=None):
        self.set(Dly_Type=kind, Dly_Sync=sync if time is None else "Free", Dly_Fdbk=fb, Dly_Tone=tone, Dly_Mix=mix)
        if time is not None: self["Dly Time"] = time
        return self

    def reverb(self, kind="Hall", time=2.5, pre=15, tone=60, mix=25):
        self.set(Rev_Type=kind, Rev_Time=time, Rev_Predly=pre, Rev_Tone=tone, Rev_Mix=mix)
        return self

    def arp(self, mode="Up", div="1/16", octaves=1, gate=50, swing=0, hold=False):
        self.set(Arp_On=True, Arp_Mode=mode, Arp_Div=div, Arp_Octaves=octaves, Arp_Gate=gate, Arp_Swing=swing, Arp_Hold=hold)
        return self

    def vol(self, db):
        self["Volume"] = db
        return self


PRESETS = []


def P(name):
    p = Patch(name)
    PRESETS.append(p)
    return p


# ============================================================================== BASS (14)
(P("BA Sync Bass").osc(1, ["Sync 1.5", "Sync 2.3", "Sync 3.7", "Sync 5.1"]).osc3("Square", -12, level=70)
 .voice("Legato", glide=60, spread=0).f1("Ladder 24", 380, 35, 40, 55)
 .amp(1, 400, 70, 80, vel=40).env(2, 1, 260, 0, 100)
 .mod("Env 2", "O1 Scan", 70).mod("Velocity", "F1 Cutoff", 20).mod("Aftertouch", "F1 Drive", 40)
 .pre("Distortion", depth=20, tone=60, mix=30).reverb("Room", 0.8, 5, 50, 8)
 .macros(char=("O1 Scan", 40), fx=("PreFX Mix", 60)))

(P("BA FM Sub").osc(1, "Sine").mut(1, "FM Linear", 25, 1.0).osc3("Sine", -12, level=60)
 .voice("Mono", spread=0).f1("LP 12", 2500, 10, 0, 20)
 .amp(1, 500, 80, 60, vel=50).env(3, 1, 180, 0, 100)
 .mod("Env 3", "M1 Depth", 40).mod("Velocity", "M1 Depth", 20).mod("Aftertouch", "M1 Depth", 30)
 .post("Distortion", depth=15, tone=55, mix=20)
 .macros(char=("M1 Depth", 50), wave=("O3 Level", 40)))

(P("BA Reese").osc(1, "Saw").mut(1, "Wav Stack", 35, 3).osc(2, "Saw", coarse=-12, fine=-12, level=80)
 .voice("Legato", glide=40, spread=10).f1("Ladder 24", 700, 25, 30, 25, 20)
 .amp(3, 600, 90, 150).env(2, 5, 700, 30, 200)
 .lfo(1, "Sine", 0.25).mod("LFO 1", "F1 Cutoff", 8).mod("Aftertouch", "M1 Depth", 40)
 .pre("Phaser", 0.15, 40, 30, 35, 30).reverb("Room", 1.0, 5, 45, 8)
 .macros(char=("M1 Depth", 60), wave=("O2 Level", -50)))

(P("BA Acid Ladder").osc(1, ["Saw", "Square"], scan=0).voice("Legato", glide=45, spread=0)
 .f1("Ladder 24", 300, 72, 30, 60, 30).amp(1, 250, 60, 60, vel=30).env(2, 1, 220, 5, 80, curve=-40)
 )
PRESETS[-1].mod("Velocity", "F1 Cutoff", 30).mod("Aftertouch", "F1 Reso", 20).post("Distortion", depth=35, amount=20, tone=55, mix=40) \
    .delay("Ping-Pong", "1/8.", 30, 50, 15).macros(wave=("O1 Scan", 100), char=("F1 Drive", 60))

(P("BA Wobble").osc(1, ["Saw", "Grit", "Rough"], scan=0).osc(2, "Square", coarse=-12, level=60)
 .voice("Mono", spread=0).f1("Ladder 24", 250, 45, 35, 0, 20)
 .amp(2, 300, 100, 120).lfo(1, "Sine", sync="1/8", trig=True)
 .mod("LFO 1", "F1 Cutoff", 40).mod("LFO 1", "O1 Scan", 50).mod("Mod Wheel", "LFO1 Rate", 50)
 .post("Distortion", depth=40, tone=50, mix=35).reverb("Room", 0.7, 0, 40, 6)
 .macros(motion=("LFO1 Rate", 50)))

(P("BA Pluck Bass").osc(1, ["PD Saw", "PD Reso"]).osc3("Sine", -12, level=55).voice("Poly", spread=10)
 .f1("LP 12", 600, 30, 10, 55, 40).amp(1, 600, 0, 150, vel=60).env(2, 1, 250, 0, 100)
 .mod("Env 2", "O1 Scan", 80).mod("Velocity", "F1 Cutoff", 25)
 .pre("Chorus", 0.4, 30, 0, 40, 20).reverb("Room", 0.9, 5, 45, 10)
 .macros())

(P("BA Growl Vowel").osc(1, ["Saw", "Buzz"]).mut(1, "PW Warp", 30).osc(2, "Square", coarse=-12, level=50)
 .voice("Legato", glide=30, spread=0).f1("Vowel", 150, 55, 40, 30)
 .amp(2, 400, 90, 100).env(2, 30, 500, 30, 150).lfo(1, "Triangle", sync="1/4")
 .mod("LFO 1", "F1 Cutoff", 30).mod("Mod Wheel", "F1 Cutoff", 50).mod("Aftertouch", "M1 Depth", 50)
 .post("Distortion", depth=25, tone=45, mix=30)
 .macros(char=("M1 Depth", 60), motion=("LFO1 Rate", 60)))

(P("BA Ring Sub").osc(1, "Sine").osc(2, "Triangle", coarse=7, level=0).ring(60).osc3("Sine", -12, level=70)
 .voice("Mono", spread=0).f1("LP 12", 1800, 15, 20, 25).amp(1, 400, 80, 90).env(2, 1, 300, 10, 100)
 .mod("Env 2", "Ring Level", 30).mod("Mod Wheel", "O2 Pitch", 8.3)
 .reverb("Room", 0.6, 0, 40, 5)
 .macros(wave=("Ring Level", 50), char=("O2 Pitch", 8.3)))

(P("BA Stack Sub").osc(1, "Soft Saw").mut(1, "Wav Stack", 20, 4).osc3("Sine", -12, level=80)
 .voice("Poly", spread=20, voices=4).f1("Ladder 24", 900, 15, 20, 20, 30).amp(5, 700, 85, 250)
 .env(2, 2, 600, 20, 200).mod("Velocity", "F1 Cutoff", 20).mod("Aftertouch", "M1 Depth", 30)
 .pre("Ensemble", 0.5, 40, 0, 50, 25)
 .macros())

(P("BA Squeeze").osc(1, "Square").mut(1, "PW Squeeze", 30).osc(2, "Saw", coarse=-12, level=55)
 .voice("Legato", glide=25, spread=0).f1("Ladder 24", 500, 40, 45, 45, 20).amp(1, 300, 75, 80)
 .env(2, 1, 280, 0, 100).env(3, 1, 400, 0, 100).mod("Env 3", "M1 Depth", 50).mod("Aftertouch", "M1 Depth", 30)
 .post("Lo-Fi", depth=20, amount=10, tone=80, mix=25)
 .macros(char=("M1 Depth", 60)))

(P("BA Dirty Fold").osc(1, ["Sine", "Fold 1", "Fold 2", "Fold 3"]).osc3("Sine", -12, level=50)
 .voice("Legato", glide=20, spread=0).f1("LP 12", 3000, 20, 30, 20, 30).amp(1, 350, 80, 90, vel=50)
 .env(2, 1, 400, 20, 120).mod("Env 2", "O1 Scan", 60).mod("Velocity", "O1 Scan", 30).mod("Aftertouch", "O1 Scan", 40)
 .pre("Distortion", depth=30, amount=30, tone=50, mix=35)
 .macros(char=("F1 Drive", 50)))

(P("BA Sync Glide").osc(1, "Saw").mut(1, "Osc Sync", 20, 1.0).osc(2, "Saw", fine=-7, level=40)
 .voice("Legato", glide=120, spread=0).f1("Ladder 24", 1200, 25, 25, 30, 30).amp(2, 500, 85, 120)
 .env(2, 1, 400, 20, 120).mod("Env 2", "M1 Depth", 60).mod("Mod Wheel", "M1 Depth", 50)
 .delay("Stereo", "1/8", 25, 45, 12).reverb("Room", 0.8, 5, 50, 8)
 .macros(char=("M1 Depth", 60)))

(P("BA Harmonic Sub").osc(1, "Sine").mut(1, "Harmonic", 40, 3).mut(2, "Harmonic", 25, 5)
 .osc3("Triangle", -12, level=60).voice("Mono", spread=0).f1("LP 12", 4000, 10)
 .amp(1, 600, 80, 100, vel=40).env(3, 1, 300, 20, 100).mod("Env 3", "M1 Depth", 40).mod("Aftertouch", "M2 Depth", 50)
 .post("Distortion", depth=10, tone=60, mix=15)
 .macros(char=("M1 Depth", 50), wave=("M2 Depth", 60)))

(P("BA Talk Box").osc(1, "Saw").mut(1, "PW Squeeze", 20).osc(2, "Square", coarse=-12, level=50)
 .voice("Mono", glide=25, spread=0).f1("Vowel", 120, 55, 30, 25).amp(5, 600, 90, 150)
 .env(2, 60, 400, 30, 150).mod("Mod Wheel", "F1 Cutoff", 60).mod("Aftertouch", "M1 Depth", 50)
 .reverb("Plate", 1.2, 10, 50, 12)
 .macros(bright=("F1 Cutoff", 60)))

# ============================================================================== LEAD (12)
(P("LD Sync Lead").osc(1, "Saw").mut(1, "Osc Sync", 10, 1.0).osc(2, "Saw", fine=8, level=45)
 .voice("Legato", glide=35, spread=0).f1("Ladder 24", 6000, 15, 25).amp(3, 600, 85, 220)
 .env(2, 1, 600, 20, 200).lfo(1, "Sine", 5.2, trig=True)
 .mod("Env 2", "M1 Depth", 55).mod("Aftertouch", "M1 Depth", 30).mod("Mod Wheel", "M1 Depth", 30).mod("LFO 1", "Pitch", 1.2)
 .delay("Ping-Pong", "1/8.", 35, 55, 22).reverb("Plate", 1.6, 20, 60, 18)
 .macros(char=("M1 Depth", 60)))

(P("LD Vox Lead").osc(1, ["Vowel A", "Vowel E", "Vowel I", "Vowel O", "Vowel U"]).osc(2, "Saw", fine=-9, level=35)
 .voice("Mono", glide=45, spread=0).f1("LP 12", 5500, 10).f2(15, 3800, 25)
 .amp(20, 600, 90, 250).lfo(1, "Sine", 5.5, trig=True)
 .mod("Mod Wheel", "O1 Scan", 100).mod("LFO 1", "Pitch", 1.5).mod("Aftertouch", "Pitch", 8.3).mod("Aftertouch", "F2 Cutoff", 25)
 .delay("Stereo", "1/4", 30, 50, 18).reverb("Hall", 2.2, 25, 55, 20)
 .macros())

(P("LD Saw Stack").osc(1, "Saw").mut(1, "Wav Stack", 40, 5).osc(2, "Saw", coarse=12, level=35)
 .voice("Legato", glide=20, spread=0).f1("Ladder 24", 4500, 20, 20, 20, 30).amp(5, 700, 90, 300)
 .env(2, 5, 500, 40, 200).lfo(1, "Sine", 5.0, trig=True))
PRESETS[-1].mod("LFO 1", "Pitch", 0.0).mod("Aftertouch", "F1 Cutoff", 25).mod("Mod Wheel", "M1 Depth", 40) \
    .delay("Ping-Pong", "1/4", 35, 50, 20).reverb("Hall", 2.0, 20, 55, 18).macros(char=("M1 Depth", 50))

(P("LD FM Whistle").osc(1, "Sine").mut(1, "FM Linear", 20, 2.0).voice("Mono", glide=60, spread=0)
 .f1("LP 12", 9000).amp(40, 600, 90, 300).lfo(1, "Sine", 6.0, trig=True).env(3, 300, 800, 40, 300)
 )
PRESETS[-1].mod("LFO 1", "Pitch", 1.0).mod("Aftertouch", "M1 Depth", 50).mod("Mod Wheel", "M1 Depth", 30) \
    .delay("Ping-Pong", "1/8.", 40, 60, 25).reverb("Hall", 2.6, 30, 65, 25).macros(char=("M1 Depth", 60))

(P("LD Square Pipe").osc(1, "Square").mut(1, "PW Orig", 25).osc(2, "Pulse 25", coarse=12, level=30)
 .voice("Legato", glide=30, spread=0).f1("LP 12", 3500, 15, 0, 25, 40).amp(10, 600, 90, 200)
 .env(2, 10, 600, 30, 200).lfo(1, "Triangle", 4.5, trig=True).lfo(2, "Sine", 0.3)
 .mod("LFO 2", "M1 Depth", 30).mod("LFO 1", "Pitch", 0.8).mod("Aftertouch", "F1 Cutoff", 30)
 .delay("Stereo", "1/8.", 30, 55, 20).reverb("Plate", 1.4, 15, 60, 15)
 .macros(char=("M1 Depth", 50)))

(P("LD Phase Lead").osc(1, "Saw").mut(1, "Phase Diff", 30).osc(2, "Saw", fine=6, level=40)
 .mut(3, "Phase Diff", 40).voice("Legato", glide=25, spread=0).f1("Ladder 24", 5000, 20, 15)
 .amp(3, 500, 90, 250).lfo(3, "Triangle", 0.4).lfo(4, "Triangle", 0.33)
 .mod("LFO 3", "M1 Depth", 25).mod("LFO 4", "M3 Depth", 25).mod("Aftertouch", "F1 Cutoff", 30)
 .pre("Chorus", 0.6, 40, 0, 40, 25).delay("Ping-Pong", "1/8.", 30, 55, 18).reverb("Hall", 1.8, 20, 60, 15)
 .macros(char=("M1 Depth", 60)))

(P("LD Harmonic").osc(1, "Triangle").mut(1, "Harmonic", 30, 3).mut(2, "Harmonic", 20, 7)
 .voice("Mono", glide=40, spread=0).f1("LP 12", 8000, 10).amp(15, 500, 85, 250)
 .lfo(1, "Sine", 5.0, trig=True).env(3, 50, 1500, 30, 400)
 .mod("Env 3", "M2 Depth", 40).mod("LFO 1", "Pitch", 1.0).mod("Aftertouch", "M1 Depth", 50)
 .delay("Tape", "1/4", 35, 45, 25).reverb("Hall", 2.0, 20, 55, 18)
 .macros(char=("M1 Depth", 50), wave=("M2 Depth", 60)))

(P("LD Fifth Lead").osc(1, "Saw").osc(2, "Saw", coarse=7, level=70).mut(1, "PW Warp", 20)
 .voice("Legato", glide=30, spread=0).f1("Ladder 24", 3500, 25, 30, 30, 30).amp(5, 600, 85, 250)
 .env(2, 3, 500, 30, 200).mod("Aftertouch", "F1 Cutoff", 30).mod("Mod Wheel", "M1 Depth", 50)
 .post("Distortion", depth=20, tone=55, mix=25).delay("Ping-Pong", "1/8", 30, 50, 18)
 .macros(char=("M1 Depth", 60)))

(P("LD Ring Solo").osc(1, "Triangle").osc(2, "Sine", coarse=19, level=0).ring(55).osc3("Saw", 0, 5, 40)
 .voice("Mono", glide=50, spread=0).f1("LP 12", 6000, 15).amp(10, 600, 90, 300)
 .lfo(1, "Sine", 5.5, trig=True).mod("LFO 1", "Pitch", 1.0).mod("Mod Wheel", "O2 Pitch", 30).mod("Aftertouch", "Ring Level", 30)
 .delay("Ping-Pong", "1/8.", 40, 55, 25).reverb("Plate", 1.8, 20, 60, 20)
 .macros(wave=("Ring Level", 40), char=("O2 Pitch", 20)))

(P("LD Talking Saw").osc(1, "Saw").mut(1, "Wav Stack", 20, 3).voice("Mono", glide=35, spread=0)
 .f1("Vowel", 200, 45, 20, 40).amp(5, 600, 90, 250).env(2, 80, 600, 40, 300)
 .lfo(1, "Sine", 5.0, trig=True).mod("LFO 1", "Pitch", 1.0).mod("Mod Wheel", "F1 Cutoff", 60).mod("Aftertouch", "F1 Cutoff", 40)
 .delay("Stereo", "1/4", 30, 50, 18).reverb("Hall", 1.8, 20, 55, 15)
 .macros(bright=("F1 Cutoff", 70)))

(P("LD Lo-Fi Chip").osc(1, ["Pulse 25", "Pulse 12", "Square"]).voice("Mono", glide=15, spread=0)
 .f1("LP 12", 9000).amp(1, 300, 80, 120).lfo(1, "Square", sync="1/16", trig=True)
 )
PRESETS[-1].mod("LFO 1", "O1 Scan", 50).mod("Aftertouch", "Pitch", 8.3) \
    .post("Lo-Fi", depth=55, amount=30, tone=75, mix=70).delay("Ping-Pong", "1/16", 40, 60, 20) \
    .macros(fx=("PostFX Mix", 30), motion=("LFO1 Rate", 50))

(P("LD Screamer").osc(1, ["Saw", "Sync 2.3"]).mut(1, "FM Linear", 15, 1.0, "OSC 2").osc(2, "Square", fine=-5, level=50)
 .voice("Legato", glide=30, spread=0).f1("Ladder 24", 4000, 35, 50, 25).amp(2, 500, 90, 250)
 .env(2, 1, 500, 40, 200).mod("Aftertouch", "M1 Depth", 40).mod("Mod Wheel", "O1 Scan", 100)
 .post("Distortion", depth=45, amount=15, tone=50, mix=45).delay("Ping-Pong", "1/8.", 35, 45, 22).reverb("Hall", 1.6, 15, 50, 15)
 .macros(char=("M1 Depth", 50)))

# ============================================================================== PAD (14)
(P("PD Scan Pad").osc(1, ["Saw", "Vowel A", "Vowel O", "Choir", "Glass", "Organ 1", "Bell", "Sine"], scan=10)
 .osc(2, ["Hollow", "Air Vox", "Organ 2", "Pipe"], coarse=12, fine=7, level=55)
 .f1("Ladder 24", 2600, 18, 0, 15, 40).amp(650, 1200, 80, 1800, vel=30).env(2, 900, 2500, 40, 1500)
 .lfo(1, "Triangle", 0.12).lfo(2, "Smooth", 0.3).voice(spread=75)
 .mod("LFO 1", "O1 Scan", 45).mod("LFO 2", "O2 Scan", 50).mod("Aftertouch", "F1 Cutoff", 30)
 .pre("Ensemble", 0.4, 45, 0, 50, 35).reverb("Hall", 3.5, 30, 55, 35)
 .macros(motion=("LFO1 Rate", 60)))

(P("PD Cloud Choir").osc(1, ["Choir", "Vowel O", "Vowel U", "Air Vox"]).osc(2, ["Vowel A", "Choir"], fine=9, level=70)
 .noise(8, "Pink").f1("LP 12", 3500, 10, 0, 0, 30).amp(1200, 2000, 90, 2500, vel=20)
 .lfo(1, "Smooth", 0.15).lfo(2, "Smooth", 0.11).voice(spread=80)
 .mod("LFO 1", "O1 Scan", 70).mod("LFO 2", "O2 Scan", 70).mod("Aftertouch", "Noise Level", 20)
 .pre("Ensemble", 0.3, 50, 0, 45, 40).reverb("Cloud", 6.0, 40, 50, 45)
 .macros(wave=("O2 Scan", 100)))

(P("PD Warm Strings").osc(1, "Saw").mut(1, "Wav Stack", 30, 4).osc(2, "Saw", coarse=-12, fine=5, level=50)
 .f1("LP 12", 2200, 10, 0, 20, 30).amp(500, 1500, 85, 1600, vel=25).env(2, 600, 2000, 40, 1500)
 .lfo(1, "Triangle", 0.4).voice(spread=70)
 )
PRESETS[-1].mod("LFO 1", "M1 Depth", 15).mod("Aftertouch", "F1 Cutoff", 30) \
    .pre("Ensemble", 0.5, 50, 0, 50, 40).reverb("Hall", 3.0, 25, 55, 30).macros(char=("M1 Depth", 50))

(P("PD PWM Dream").osc(1, "Saw").mut(1, "PW Orig", 35).osc(2, "Saw", fine=9, level=90).mut(3, "PW Orig", 35)
 .f1("LP 12", 4200, 5, 0, 0, 30).amp(380, 900, 85, 1100, vel=25)
 .lfo(3, "Triangle", 0.7).lfo(4, "Triangle", 0.53).voice(spread=70)
 .mod("LFO 3", "M1 Depth", 30).mod("LFO 4", "M3 Depth", 30).mod("Aftertouch", "F1 Cutoff", 25)
 .pre("Chorus", 0.5, 40, 10, 45, 30).reverb("Hall", 2.8, 20, 55, 28)
 .macros(char=("M1 Depth", 40)))

(P("PD Glass Halo").osc(1, ["Glass", "Bell", "Sine"]).osc(2, "Sine", coarse=19, level=25).mut(1, "Harmonic", 20, 9)
 .f1("LP 12", 9000).amp(800, 2000, 70, 2500).env(3, 1500, 3000, 20, 2000)
 .lfo(1, "Sine", 0.08).voice(spread=80)
 .mod("Env 3", "O1 Scan", 80).mod("LFO 1", "M1 Depth", 20).mod("Aftertouch", "O2 Level", 40)
 .delay("Ping-Pong", "1/4.", 40, 65, 25).reverb("Cloud", 7.0, 50, 70, 45)
 .macros())

(P("PD Dark Matter").osc(1, ["Dark", "Hum", "Throat"]).osc(2, "Sine", coarse=-12, level=60).noise(10, "Pink", 100)
 .f2(20, 900, 30, 0, 0, "Parallel").f1("Ladder 24", 700, 30, 20, 10)
 .amp(1500, 2000, 90, 3000).lfo(1, "Smooth", 0.07).lfo(2, "Sine", 0.05).voice(spread=60)
 .mod("LFO 1", "O1 Scan", 80).mod("LFO 2", "F2 Cutoff", 40).mod("Aftertouch", "F1 Cutoff", 30)
 .reverb("Cloud", 9.0, 60, 40, 45).delay("Tape", "1/2", 45, 40, 20)
 .macros(bright=("F1 Cutoff", 50)))

(P("PD Vowel Swell").osc(1, "Saw").mut(1, "Wav Stack", 25, 3).f1("Vowel", 100, 40)
 .amp(900, 1500, 90, 2000).env(2, 2500, 3000, 60, 2000).lfo(1, "Triangle", 0.2).voice(spread=70)
 .set(F1_Env=40).mod("LFO 1", "F1 Cutoff", 15).mod("Mod Wheel", "F1 Cutoff", 50).mod("Aftertouch", "M1 Depth", 30)
 .pre("Ensemble", 0.4, 50, 0, 50, 35).reverb("Hall", 4.0, 30, 55, 35)
 .macros(bright=("F1 Cutoff", 60)))

(P("PD FM Atmos").osc(1, "Sine").mut(1, "FM Linear", 20, 3.5).osc(2, "Triangle", coarse=12, fine=5, level=40)
 .mut(3, "FM Linear", 15, 0.5).f1("LP 12", 6000, 10).amp(1200, 2000, 80, 2500)
 .lfo(3, "Smooth", 0.2).lfo(4, "Sine", 0.13).voice(spread=75)
 .mod("LFO 3", "M1 Depth", 25).mod("LFO 4", "M3 Depth", 25).mod("Aftertouch", "M1 Depth", 30)
 .pre("Phaser", 0.1, 40, 30, 40, 25).delay("Ping-Pong", "1/4", 40, 55, 20).reverb("Cloud", 6.0, 40, 55, 40)
 .macros(char=("M1 Depth", 50)))

(P("PD Lush Stack").osc(1, "Dbl Saw").mut(1, "Wav Stack", 50, 6).osc(2, "Saw Oct", coarse=-12, level=60)
 .mut(3, "Wav Stack", 30, 4).f1("Ladder 24", 3000, 10, 0, 15, 30).amp(300, 1500, 85, 1500)
 .env(2, 500, 2000, 40, 1500).voice(spread=90)
 .mod("Aftertouch", "F1 Cutoff", 30).mod("Mod Wheel", "M1 Depth", 30)
 .pre("Chorus", 0.3, 40, 0, 50, 30).reverb("Hall", 3.0, 25, 60, 30)
 .macros(char=("M1 Depth", 50)))

(P("PD Ring Mist").osc(1, "Sine").osc(2, "Triangle", coarse=5, fine=3, level=0).ring(50).noise(6, "Pink")
 .f1("BP 12", 1500, 40, 0, 0, 30).amp(1500, 2000, 90, 3000).lfo(1, "Smooth", 0.1)
 .lfo(2, "Sine", 0.07).voice(spread=80).mod("LFO 1", "F1 Cutoff", 40).mod("LFO 2", "O2 Pitch", 1.0)
 .mod("Aftertouch", "Ring Level", 30)
 .delay("Tape", "1/4.", 45, 45, 25).reverb("Cloud", 8.0, 50, 55, 45)
 .macros(wave=("Ring Level", 40)))

(P("PD Breathing").osc(1, ["Air Vox", "Choir", "Hollow"]).noise(15, "Pink").f1("LP 12", 2500, 20, 0, 0, 30)
 .amp(800, 1500, 90, 2200).env(3, 2000, 2500, 0, 1000, loop=True).voice(spread=70)
 .mod("Env 3", "O1 Scan", 100).mod("Env 3", "F1 Cutoff", 20).mod("Env 3", "Noise Level", 10)
 .pre("Ensemble", 0.3, 40, 0, 50, 30).reverb("Hall", 4.0, 30, 50, 35)
 .macros(motion=("O1 Scan", 40)))

(P("PD Hollow Organ").osc(1, ["Hollow", "Organ 2", "Pipe"]).osc(2, "Organ 1", coarse=12, level=40)
 .f1("LP 12", 5000, 5).amp(400, 1000, 90, 1200).lfo(1, "Sine", 0.25).voice(spread=60)
 .mod("LFO 1", "O1 Scan", 40).mod("Aftertouch", "O2 Level", 40)
 .pre("Phaser", 0.2, 40, 20, 45, 25).reverb("Hall", 3.0, 20, 55, 30)
 .macros())

(P("PD Shimmer Glass").osc(1, ["Glass", "Sine"]).osc(2, "Glass", coarse=12, level=45).osc3("Sine", 24, level=20)
 .f1("LP 12", 10000).amp(1000, 2000, 80, 3000).env(3, 2500, 3000, 50, 2000).voice(spread=85)
 .mod("Env 3", "O1 Scan", 60).mod("Aftertouch", "O3 Level", 40)
 .delay("Ping-Pong", "1/4.", 55, 75, 30).reverb("Cloud", 10.0, 50, 80, 50)
 .macros())

(P("PD Comb Tide").osc(1, ["Comb 3", "Comb 5", "Saw"]).mut(1, "Phase Diff", 30).f1("Ladder 24", 2000, 30)
 .f2(50, 1200, 40, 0, 0, "Serial").amp(1000, 1500, 90, 2500).lfo(3, "Sine", 0.09).lfo(4, "Triangle", 0.06)
 .voice(spread=70).mod("LFO 3", "M1 Depth", 40).mod("LFO 4", "F2 Morph", 40).mod("Aftertouch", "F1 Cutoff", 30)
 .pre("Flanger", 0.08, 50, 40, 40, 30).reverb("Hall", 4.0, 30, 50, 35)
 .macros(char=("M1 Depth", 50)))

# ============================================================================== KEYS (10)
(P("KY Glass Keys").osc(1, ["Sine", "Organ 2", "Glass", "Bell"]).osc(2, "Sine", coarse=19, level=25)
 .f1("LP 12", 9000).amp(1, 1600, 25, 700, vel=70).env(2, 1, 900, 0, 500).voice(spread=50)
 .mod("Env 2", "O1 Scan", 100).mod("Velocity", "O1 Scan", 30).mod("Aftertouch", "O2 Level", 40)
 .pre("Chorus", 0.5, 35, 0, 50, 25).reverb("Room", 1.4, 10, 60, 20)
 .macros())

(P("KY FM E-Piano").osc(1, "Sine").mut(1, "FM Linear", 12, 1.0).osc(2, "Sine", coarse=12, level=20).mut(3, "FM Linear", 20, 7)
 .f1("LP 12", 8000).amp(1, 2500, 20, 500, vel=60, curve=-30).env(3, 1, 900, 5, 400)
 .voice(spread=40).mod("Env 3", "M1 Depth", 35).mod("Velocity", "M1 Depth", 30).mod("Env 3", "M3 Depth", 30)
 .pre("Tremolo", 4.5, 30, 0, 100, 40).post("Chorus", 0.6, 30, 0, 50, 20).reverb("Room", 1.2, 10, 55, 18)
 .macros(char=("M1 Depth", 40), fx=("PreFX Mix", 50)))

(P("KY Phase Clav").osc(1, "Pulse 25").mut(1, "Phase Diff", 40).f1("HP 12", 200, 20, 0, 0, 0)
 .f2(20, 5000, 25, 30, 0, "Serial").amp(1, 500, 30, 150, vel=70).env(2, 1, 250, 0, 100)
 .voice(spread=30).mod("Velocity", "M1 Depth", 40).mod("Aftertouch", "F2 Morph", 30)
 .pre("Phaser", 0.6, 50, 40, 50, 35).reverb("Room", 0.8, 5, 55, 12)
 .macros(char=("M1 Depth", 50)))

(P("KY Vintage Keys").osc(1, ["Triangle", "Soft Saw"]).osc(2, "Sine", coarse=12, level=30)
 .f1("Ladder 24", 3500, 10, 15, 20, 50).amp(2, 1800, 30, 600, vel=60).env(2, 1, 800, 10, 400)
 .voice(spread=40).mod("Velocity", "O1 Scan", 60).mod("Velocity", "F1 Cutoff", 20)
 .pre("Chorus", 0.7, 45, 10, 45, 40).reverb("Room", 1.3, 10, 50, 18)
 .macros())

(P("KY Toy Piano").osc(1, ["Bell", "Metal"]).mut(1, "Harmonic", 25, 4).f1("LP 12", 7000, 10)
 .amp(1, 900, 0, 400, vel=60).env(3, 1, 400, 0, 200).voice(spread=50)
 .mod("Env 3", "M1 Depth", 40).mod("Velocity", "O1 Scan", 50)
 .post("Lo-Fi", depth=30, amount=5, tone=80, mix=30).delay("Stereo", "1/8.", 25, 60, 15).reverb("Room", 1.0, 5, 65, 15)
 .macros(char=("M1 Depth", 50)))

(P("KY Wurly Trem").osc(1, ["Triangle", "Square"]).mut(1, "PW Warp", 15).f1("LP 12", 3000, 15, 20, 20, 40)
 .amp(1, 1500, 35, 400, vel=60).env(2, 1, 600, 10, 300).voice(spread=30)
 .mod("Velocity", "O1 Scan", 70).mod("Velocity", "M1 Depth", 30)
 .pre("Tremolo", 5.5, 45, 20, 100, 60).reverb("Room", 1.1, 5, 50, 15)
 .macros(fx=("PreFX Mix", 40)))

(P("KY Digi Keys").osc(1, ["FM 1:2", "FM 1:3", "FM Hard"]).osc(2, "Sine", coarse=12, level=30)
 .f1("LP 12", 6000, 10, 0, 30, 40).amp(1, 1200, 30, 500, vel=60).env(2, 1, 500, 0, 300)
 .voice(spread=50).mod("Env 2", "O1 Scan", 70).mod("Velocity", "O1 Scan", 40).mod("Aftertouch", "F1 Cutoff", 25)
 .pre("Chorus", 0.5, 35, 0, 50, 30).delay("Ping-Pong", "1/8.", 25, 60, 15).reverb("Hall", 1.6, 15, 60, 18)
 .macros())

(P("KY Harpsichord").osc(1, "Pulse 12").mut(1, "PW Squeeze", 15).osc(2, "Saw", coarse=12, level=40)
 .f1("HP 12", 300, 10).amp(1, 900, 0, 350, vel=40).voice(spread=40)
 .mod("Velocity", "M1 Depth", 30).mod("Random", "O2 Pitch", 0.5)
 .reverb("Room", 1.2, 10, 60, 18)
 .macros(bright=("F1 Cutoff", 30)))

(P("KY Soft Rhodes").osc(1, "Sine").mut(1, "Harmonic", 15, 2).osc(2, "Sine", coarse=24, level=10)
 .f1("LP 12", 5000).amp(2, 3000, 20, 700, vel=60, curve=-20).env(3, 1, 1200, 0, 400)
 .voice(spread=50).mod("Env 3", "O2 Level", 30).mod("Velocity", "M1 Depth", 40)
 .pre("Tremolo", 3.5, 35, 0, 100, 50).post("Chorus", 0.4, 30, 0, 50, 20).reverb("Room", 1.3, 10, 55, 18)
 .macros(char=("M1 Depth", 40)))

(P("KY Mallet Pad").osc(1, ["Sine", "Hollow"]).osc(2, "Triangle", coarse=12, level=35)
 .f1("LP 12", 6000, 5).amp(5, 1800, 40, 1200, vel=50).env(2, 1, 1000, 0, 500)
 .voice(spread=60).mod("Env 2", "O1 Scan", 80).mod("Aftertouch", "F1 Cutoff", 30)
 .pre("Ensemble", 0.4, 40, 0, 50, 30).delay("Stereo", "1/4", 30, 55, 15).reverb("Hall", 2.5, 20, 60, 28)
 .macros())

# ============================================================================== PLUCK (8)
(P("PL Fold Pluck").osc(1, ["Sine", "Fold 1", "Fold 2", "Fold 3", "FM Hard"]).osc(2, "FM 1:2", coarse=12, level=30)
 .f1("BP 12", 900, 45, 0, 40, 70).amp(1, 420, 0, 350, vel=60).env(2, 1, 220, 0, 100).voice(spread=40)
 .mod("Env 2", "O1 Scan", 85).mod("Velocity", "O1 Scan", 40).mod("Random", "Pan", 40)
 .delay("Ping-Pong", "1/8.", 35, 55, 22).reverb("Hall", 1.8, 15, 55, 18)
 .macros())

(P("PL Sync Pluck").osc(1, "Saw").mut(1, "Osc Sync", 0, 1.0).f1("Ladder 24", 2500, 25, 10, 40, 40)
 .amp(1, 500, 0, 300, vel=60).env(2, 1, 300, 0, 150).env(3, 1, 250, 0, 150).voice(spread=40)
 .mod("Env 3", "M1 Depth", 60).mod("Velocity", "M1 Depth", 30)
 .delay("Ping-Pong", "1/16", 40, 55, 22).reverb("Plate", 1.5, 15, 60, 18)
 .macros(char=("M1 Depth", 50)))

(P("PL Koto").osc(1, ["Comb 3", "Triangle"]).mut(1, "Harmonic", 20, 5).f1("LP 12", 5000, 15, 0, 25, 40)
 .amp(1, 1200, 0, 600, vel=60, curve=-40).env(2, 1, 400, 0, 200).voice(spread=40)
 )
PRESETS[-1].mod("Env 2", "O1 Scan", 70).mod("Velocity", "M1 Depth", 30) \
    .delay("Stereo", "1/8.", 25, 60, 15).reverb("Hall", 2.0, 15, 60, 20).macros(char=("M1 Depth", 40))

(P("PL Glass Arp Pl").osc(1, ["Glass", "Sine"]).osc(2, "Glass", coarse=12, fine=5, level=40)
 .f1("LP 12", 7000).amp(1, 600, 0, 500, vel=50).env(2, 1, 500, 0, 300).voice(spread=70)
 .mod("Env 2", "O1 Scan", 80).mod("Random", "Pan", 50)
 .delay("Ping-Pong", "1/8.", 50, 65, 30).reverb("Cloud", 4.0, 20, 70, 30)
 .macros())

(P("PL Wood Pluck").osc(1, ["PD Reso", "PD Reso2"]).f1("LP 12", 3500, 20, 0, 30, 50)
 .amp(1, 350, 0, 200, vel=70).env(2, 1, 150, 0, 100).voice(spread=30)
 .mod("Env 2", "O1 Scan", 100).mod("Velocity", "F1 Cutoff", 25).mod("Random", "O1 Scan", 15)
 .delay("Stereo", "1/16", 20, 55, 12).reverb("Room", 1.0, 5, 55, 15)
 .macros())

(P("PL Stack Pluck").osc(1, "Saw").mut(1, "Wav Stack", 35, 4).f1("Ladder 24", 1500, 25, 10, 50, 40)
 .amp(1, 600, 0, 400, vel=50).env(2, 1, 350, 0, 200).voice(spread=70)
 .mod("Velocity", "F1 Cutoff", 25).mod("Aftertouch", "M1 Depth", 30)
 .pre("Chorus", 0.5, 30, 0, 50, 20).delay("Ping-Pong", "1/8.", 40, 55, 25).reverb("Hall", 2.2, 20, 55, 22)
 .macros(char=("M1 Depth", 50)))

(P("PL Ring Pluck").osc(1, "Sine").osc(2, "Sine", coarse=17, level=0).ring(70).f1("LP 12", 6000, 10, 0, 20, 40)
 .amp(1, 500, 0, 400, vel=60).env(2, 1, 300, 0, 200).voice(spread=50)
 .mod("Random", "O2 Pitch", 2.0).mod("Velocity", "Ring Level", 20)
 .delay("Ping-Pong", "1/8", 45, 60, 25).reverb("Hall", 2.0, 20, 60, 22)
 .macros(wave=("Ring Level", 30), char=("O2 Pitch", 10)))

(P("PL Squeeze Plk").osc(1, "Square").mut(1, "PW Squeeze", 0).f1("Ladder 24", 3000, 30, 20, 30, 50)
 .amp(1, 400, 0, 250, vel=60).env(3, 1, 200, 0, 100).voice(spread=40)
 .mod("Env 3", "M1 Depth", 70).mod("Velocity", "M1 Depth", 20)
 .post("Lo-Fi", depth=25, amount=5, tone=70, mix=25).delay("Ping-Pong", "1/16", 35, 55, 20).reverb("Room", 1.2, 5, 55, 15)
 .macros(char=("M1 Depth", 60)))

# ============================================================================== BELL (6)
(P("BL FM Bells").osc(1, "Sine").mut(1, "FM Linear", 15, 3.5).osc(2, "Sine", coarse=12, fine=4, level=35)
 .mut(3, "FM Linear", 10, 1.0, "OSC 1").f1("LP 12", 14000).amp(1, 2400, 0, 1400, vel=60)
 .env(3, 1, 700, 10, 600).voice(spread=55)
 .mod("Env 3", "M1 Depth", 45).mod("Velocity", "M1 Depth", 25).mod("Aftertouch", "M3 Depth", 40)
 .delay("Ping-Pong", "1/4", 35, 65, 20).reverb("Hall", 3.0, 20, 65, 28)
 .macros(char=("M1 Depth", 40)))

(P("BL Tubular").osc(1, "Bell").mut(1, "Harmonic", 25, 11).osc(2, "Sine", coarse=24, fine=7, level=20)
 .f1("LP 12", 9000).amp(1, 4000, 0, 3000, vel=50, curve=-30).env(3, 1, 1500, 0, 800).voice(spread=50)
 .mod("Env 3", "M1 Depth", 30).mod("Velocity", "O2 Level", 20)
 .reverb("Hall", 4.0, 25, 60, 30)
 .macros(char=("M1 Depth", 40)))

(P("BL Metal Chime").osc(1, ["Metal", "Bell"]).osc(2, "Sine", coarse=31, level=0).ring(40)
 .f1("HP 12", 400, 10).amp(1, 3000, 0, 2500, vel=50).env(2, 1, 1000, 0, 600).voice(spread=70)
 .mod("Env 2", "O1 Scan", 70).mod("Velocity", "Ring Level", 30).mod("Random", "O2 Pitch", 1.0)
 .delay("Ping-Pong", "1/8.", 40, 70, 20).reverb("Cloud", 5.0, 20, 70, 35)
 .macros(wave=("Ring Level", 40)))

(P("BL Glass Bowl").osc(1, "Glass").mut(1, "Harmonic", 20, 6).osc(2, "Sine", coarse=12, fine=-6, level=40)
 .f1("LP 12", 8000).amp(300, 5000, 30, 4000).lfo(1, "Sine", 0.3).voice(spread=80)
 .mod("LFO 1", "M1 Depth", 15).mod("LFO 1", "O2 Pitch", 0.3)
 .reverb("Cloud", 8.0, 30, 65, 45)
 .macros(char=("M1 Depth", 40)))

(P("BL Music Box").osc(1, ["Bell", "Glass"]).osc(2, "Sine", coarse=24, level=20).f1("LP 12", 9000)
 .amp(1, 1500, 0, 900, vel=40).env(2, 1, 700, 0, 400).voice(spread=50)
 .mod("Env 2", "O1 Scan", 60).mod("Random", "Pitch", 0.2)
 .post("Lo-Fi", depth=20, amount=0, tone=75, mix=25).delay("Stereo", "1/8.", 30, 65, 18).reverb("Room", 1.5, 10, 65, 25)
 .macros())

(P("BL Gamelan").osc(1, "Bell").mut(1, "FM Linear", 12, 2.76).osc(2, "Metal", coarse=12, level=30)
 .f1("LP 12", 10000).amp(1, 2500, 0, 1800, vel=60).env(3, 1, 500, 0, 300).voice(spread=60)
 .mod("Env 3", "M1 Depth", 50).mod("Velocity", "M1 Depth", 30)
 .delay("Ping-Pong", "1/8", 30, 60, 18).reverb("Hall", 3.0, 20, 60, 28)
 .macros(char=("M1 Depth", 50)))

# ============================================================================== ARP (10)
(P("AR Glass Arp").osc(1, ["Glass", "Bell"]).osc(2, "Sine", coarse=12, level=30).f1("LP 12", 7000)
 .amp(1, 400, 0, 200, vel=40).env(2, 1, 300, 0, 150).voice(spread=60)
 .arp("Up", "1/16", 2, 45).mod("Env 2", "O1 Scan", 70)
 .delay("Ping-Pong", "1/8.", 45, 65, 28).reverb("Hall", 2.5, 15, 65, 25)
 .macros())

(P("AR Sync Seq").osc(1, "Saw").mut(1, "Osc Sync", 20, 1.0).f1("Ladder 24", 1800, 35, 20, 40, 40)
 .amp(1, 250, 0, 100).env(2, 1, 180, 0, 80).lfo(3, "Triangle", sync="2 Bars").voice(spread=30)
 .arp("Up-Down", "1/16", 2, 40).mod("LFO 3", "M1 Depth", 50).mod("Velocity", "F1 Cutoff", 20)
 .delay("Ping-Pong", "1/8.", 40, 55, 25).reverb("Room", 1.2, 5, 55, 15)
 .macros(char=("M1 Depth", 50)))

(P("AR Acid Run").osc(1, "Saw").voice("Mono", spread=0).f1("Ladder 24", 400, 70, 35, 55, 30)
 .amp(1, 200, 50, 60).env(2, 1, 180, 0, 80, curve=-40).lfo(3, "Sine", sync="1 Bar")
 .arp("Played", "1/16", 2, 55, 20))
PRESETS[-1].mod("LFO 3", "F1 Cutoff", 25).mod("Random", "F1 Cutoff", 10) \
    .post("Distortion", depth=40, amount=20, tone=55, mix=40).delay("Ping-Pong", "1/8.", 35, 50, 20) \
    .macros(char=("F1 Drive", 50))

(P("AR Pluck Chords").osc(1, ["PD Saw", "PD Reso"]).osc(2, "Saw", fine=7, level=40).f1("LP 12", 3000, 15, 0, 40, 40)
 .amp(1, 300, 0, 150, vel=50).env(2, 1, 200, 0, 100).voice(spread=60)
 .arp("Chord", "1/8", 1, 30, 25).mod("Env 2", "O1 Scan", 60)
 .pre("Chorus", 0.5, 35, 0, 50, 25).delay("Ping-Pong", "1/8.", 40, 55, 25).reverb("Hall", 2.0, 15, 55, 22)
 .macros())

(P("AR FM Cascade").osc(1, "Sine").mut(1, "FM Linear", 20, 2.0).f1("LP 12", 9000)
 .amp(1, 500, 0, 300, vel=50).env(3, 1, 200, 0, 100).voice(spread=70)
 .arp("Down", "1/16T", 3, 40).mod("Env 3", "M1 Depth", 40).mod("Random", "M1 Depth", 15)
 .delay("Ping-Pong", "1/4", 45, 60, 25).reverb("Hall", 3.0, 20, 60, 28)
 .macros(char=("M1 Depth", 50)))

(P("AR Random Bells").osc(1, "Bell").mut(1, "Harmonic", 20, 5).osc(2, "Sine", coarse=19, level=20)
 .f1("LP 12", 9000).amp(1, 900, 0, 600, vel=50).voice(spread=80)
 .arp("Random", "1/16", 3, 35).mod("Random", "Pan", 60).mod("Random", "M1 Depth", 20)
 .delay("Ping-Pong", "1/8.", 50, 70, 30).reverb("Cloud", 5.0, 20, 70, 35)
 .macros(char=("M1 Depth", 40)))

(P("AR Chip Arp").osc(1, ["Pulse 25", "Pulse 12"]).voice(spread=20).f1("LP 12", 10000)
 .amp(1, 150, 60, 50).lfo(1, "Square", sync="1/32", trig=True)
 .arp("Up", "1/32", 2, 70).mod("LFO 1", "O1 Scan", 50)
 .post("Lo-Fi", depth=50, amount=20, tone=80, mix=60).delay("Stereo", "1/8", 30, 60, 15)
 .macros(fx=("PostFX Mix", 30)))

(P("AR Vowel Steps").osc(1, "Saw").mut(1, "Wav Stack", 20, 3).f1("Vowel", 300, 50, 20, 0)
 .amp(1, 300, 40, 100).lfo(3, "S&H", sync="1/16", trig=False).voice(spread=50)
 .arp("Up-Down", "1/16", 2, 60).mod("LFO 3", "F1 Cutoff", 40)
 .delay("Ping-Pong", "1/8.", 35, 55, 22).reverb("Room", 1.2, 5, 55, 15)
 .macros(bright=("F1 Cutoff", 60)))

(P("AR Swing Keys").osc(1, ["Soft Saw", "Saw"]).osc(2, "Triangle", coarse=12, level=50).f1("LP 12", 5000, 10, 0, 20, 40)
 .amp(1, 500, 20, 200, vel=60).env(2, 1, 300, 0, 150).voice(spread=50)
 .arp("Played", "1/8", 2, 50, 35).mod("Velocity", "O1 Scan", 60)
 .pre("Chorus", 0.5, 35, 0, 50, 25).delay("Stereo", "1/4", 25, 55, 15).reverb("Room", 1.3, 10, 55, 18)
 .macros())

(P("AR Hold Drone").osc(1, ["Hollow", "Vowel O", "Choir"]).osc(2, "Sine", coarse=-12, level=50).f1("LP 12", 3000, 20)
 .amp(5, 600, 60, 400).env(3, 1500, 1500, 0, 800, loop=True).voice(spread=70)
 .arp("Up", "1/8T", 2, 80, 0, True).mod("Env 3", "O1 Scan", 100).mod("Env 3", "F1 Cutoff", 15)
 .delay("Tape", "1/4.", 50, 45, 30).reverb("Cloud", 6.0, 30, 55, 35)
 .macros())

# ============================================================================== STRINGS / BRASS (6)
(P("ST Ensemble").osc(1, "Saw").mut(1, "Wav Stack", 25, 4).osc(2, "Pulse 40", coarse=12, level=40)
 .f1("LP 12", 3500, 5, 0, 10, 30).amp(250, 1000, 90, 900, vel=30).voice(spread=70)
 .mod("Aftertouch", "F1 Cutoff", 30).mod("Mod Wheel", "M1 Depth", 30)
 .pre("Ensemble", 0.6, 60, 0, 50, 55).reverb("Hall", 2.5, 20, 55, 25)
 .macros(char=("M1 Depth", 40)))

(P("ST Brass Section").osc(1, "Saw").osc(2, "Saw", fine=7, level=80).f1("Ladder 24", 1200, 15, 15, 45, 50)
 .amp(40, 600, 85, 300, vel=50).env(2, 60, 500, 40, 300, curve=-20).voice(spread=50)
 )
PRESETS[-1].mod("Velocity", "F1 Cutoff", 25).mod("Aftertouch", "F1 Cutoff", 25) \
    .pre("Chorus", 0.4, 25, 0, 50, 15).reverb("Hall", 1.8, 15, 55, 18).macros()

(P("ST Sync Brass").osc(1, "Saw").mut(1, "Osc Sync", 10, 1.0).osc(2, "Saw", fine=-6, level=60)
 .f1("Ladder 24", 2000, 15, 20, 35, 40).amp(30, 500, 85, 300, vel=50).env(2, 40, 400, 40, 300)
 .env(3, 50, 600, 20, 300).voice(spread=50)
 .mod("Env 3", "M1 Depth", 40).mod("Aftertouch", "M1 Depth", 30)
 .reverb("Hall", 2.0, 15, 55, 20)
 .macros(char=("M1 Depth", 50)))

(P("ST Cello Bow").osc(1, ["Saw", "Reed"]).mut(1, "PW Warp", 15).voice("Mono", glide=40, spread=0)
 .f1("LP 12", 2500, 15, 10, 15, 50).amp(180, 500, 90, 400).lfo(1, "Sine", 5.0, trig=True)
 .env(2, 300, 1000, 50, 400).mod("LFO 1", "Pitch", 0.8).mod("Aftertouch", "O1 Scan", 70).mod("Mod Wheel", "F1 Cutoff", 30)
 .reverb("Hall", 2.5, 20, 55, 25)
 .macros())

(P("ST Pizzicato").osc(1, ["Saw", "Comb 3"]).f1("LP 12", 2500, 15, 0, 40, 50)
 .amp(1, 300, 0, 200, vel=60).env(2, 1, 150, 0, 100).voice(spread=60)
 .mod("Velocity", "F1 Cutoff", 30).mod("Random", "O1 Scan", 30)
 .reverb("Hall", 2.0, 15, 55, 25)
 .macros())

(P("ST Horn Swell").osc(1, ["Soft Saw", "Hollow"]).osc(2, "Saw", coarse=-12, level=40)
 .f1("Ladder 24", 900, 10, 10, 50, 40).amp(400, 1000, 90, 600, vel=40).env(2, 600, 1200, 50, 500)
 .voice(spread=40).mod("Aftertouch", "F1 Cutoff", 30).mod("Env 2", "O1 Scan", 40)
 .pre("Chorus", 0.3, 25, 0, 50, 15).reverb("Hall", 2.5, 20, 50, 25)
 .macros())

# ============================================================================== ORGAN (3)
(P("OR Drawbars").osc(1, ["Organ 1", "Organ 2"]).osc(2, "Sine", coarse=12, level=35).osc3("Sine", -12, level=40)
 .f1("LP 12", 9000).amp(3, 100, 100, 60).voice(spread=30)
 .mod("Mod Wheel", "O1 Scan", 100).mod("Aftertouch", "O2 Level", 40)
 .pre("Chorus", 6.0, 40, 0, 60, 50).post("Distortion", depth=10, tone=60, mix=20).reverb("Room", 1.2, 10, 55, 15)
 .macros(fx=("PreFX Mix", 50)))

(P("OR Pipe Organ").osc(1, ["Pipe", "Hollow"]).osc(2, "Pipe", coarse=12, level=50).osc3("Pipe", 19, level=25)
 .f1("LP 12", 7000).amp(60, 200, 100, 600).voice(spread=50)
 .mod("Mod Wheel", "O1 Scan", 100).reverb("Hall", 5.0, 40, 50, 35)
 .macros())

(P("OR Rotary Perc").osc(1, "Organ 1").mut(1, "Harmonic", 30, 3).f1("LP 12", 8000)
 .amp(2, 100, 100, 60).env(3, 1, 300, 0, 100).voice(spread=20)
 .mod("Env 3", "M1 Depth", 30).mod("Mod Wheel", "M1 Depth", 30)
 .pre("Tremolo", 6.5, 30, 0, 100, 50).post("Distortion", depth=15, tone=55, mix=25).reverb("Room", 1.0, 5, 55, 12)
 .macros(fx=("PreFX Mix", 40), char=("M1 Depth", 40)))

# ============================================================================== VOX (4)
(P("VX Mutant Choir").osc(1, ["Vowel A", "Vowel O", "Choir"]).mut(1, "Wav Stack", 25, 4).osc(2, "Vowel E", fine=8, level=60)
 .f1("LP 12", 4000, 10).amp(600, 1500, 90, 1800).lfo(1, "Smooth", 0.25).voice(spread=80)
 .mod("LFO 1", "O1 Scan", 60).mod("Aftertouch", "M1 Depth", 30).mod("Mod Wheel", "O1 Scan", 50)
 .pre("Ensemble", 0.4, 50, 0, 50, 40).reverb("Hall", 3.5, 25, 55, 35)
 .macros(char=("M1 Depth", 40)))

(P("VX Robot Talk").osc(1, ["Saw", "Buzz"]).mut(1, "PW Squeeze", 20).osc(2, "Square", coarse=-12, level=70)
 .f1("Vowel", 200, 50, 45, 0).voice("Mono", glide=30, spread=0)
 .amp(5, 400, 90, 150).lfo(3, "S&H", sync="1/8").mod("LFO 3", "F1 Cutoff", 50).mod("Mod Wheel", "F1 Cutoff", 50)
 .post("Lo-Fi", depth=35, amount=15, tone=70, mix=40).delay("Ping-Pong", "1/8", 30, 50, 18)
 .macros(bright=("F1 Cutoff", 60)))

(P("VX Whisper Vox").osc(1, ["Air Vox", "Vowel I"]).osc(2, "Vowel A", fine=8, level=60).noise(30, "White").f1("Vowel", 400, 50, 25)
 .amp(300, 1000, 80, 1200).lfo(1, "Triangle", 0.3).voice(spread=70)
 .mod("LFO 1", "F1 Cutoff", 30).mod("LFO 1", "O1 Scan", 40).mod("Aftertouch", "Noise Level", 20)
 .reverb("Cloud", 5.0, 30, 55, 40)
 .macros())

(P("VX Throat Sing").osc(1, ["Throat", "Hum", "Vowel U"]).mut(1, "Harmonic", 25, 8).f1("LP 12", 3000, 15)
 .amp(400, 1000, 90, 1500).lfo(1, "Sine", 0.2).voice(spread=60)
 .mod("LFO 1", "M1 Depth", 25).mod("Mod Wheel", "O1 Scan", 100).mod("Aftertouch", "M1 Depth", 30)
 .reverb("Hall", 3.5, 30, 50, 35)
 .macros(char=("M1 Depth", 40)))

# ============================================================================== FX / DRONE (8)
(P("FX Mutant Drone").osc(1, ["Hollow", "Vowel O", "Throat"]).mut(1, "Harmonic", 45, 5).mut(2, "Phase Diff", 30)
 .osc(2, "Sine", coarse=7, level=20).ring(35).noise(12, "Pink", 100).f2(50, 2000, 50, 0, 0, "Parallel")
 .f1("Vowel", 400, 40).amp(800, 500, 100, 2500).env(3, 1500, 2500, 0, 1000, loop=True)
 .lfo(3, "Smooth", 0.15).lfo(4, "Sine", 0.07).voice(spread=60)
 .mod("Env 3", "O1 Scan", 100).mod("LFO 3", "M2 Depth", 40).mod("LFO 4", "F1 Cutoff", 50).mod("Aftertouch", "Ring Level", 40)
 .delay("Tape", "1/4.", 45, 45, 20).reverb("Cloud", 8.0, 40, 50, 40)
 .macros(char=("M1 Depth", 50)))

(P("FX Riser").osc(1, "Saw").mut(1, "Wav Stack", 40, 5).noise(25, "White", 100)
 .f2(80, 500, 40, 0, 0, "Parallel").f1("Ladder 24", 300, 40).amp(4000, 1000, 100, 1500)
 .env(3, 6000, 1000, 100, 1500).voice(spread=80)
 .mod("Env 3", "F1 Cutoff", 70).mod("Env 3", "F2 Cutoff", 60).mod("Env 3", "Pitch", 50).mod("Env 3", "M1 Depth", 40)
 .pre("Phaser", 0.5, 60, 50, 50, 40).delay("Ping-Pong", "1/8", 50, 60, 25).reverb("Cloud", 6.0, 20, 60, 40)
 .macros())

(P("FX Laser Zap").osc(1, "Saw").mut(1, "Osc Sync", 100, 2.0).f1("LP 12", 8000, 30)
 .amp(1, 300, 0, 200).env(3, 1, 250, 0, 100, curve=-60).voice(spread=50)
 .mod("Env 3", "Pitch", 80).mod("Env 3", "M1 Depth", -80)
 .delay("Ping-Pong", "1/16", 50, 55, 25).reverb("Plate", 1.5, 5, 60, 18)
 .macros(char=("M1 Depth", -50)))

(P("FX Space Wind").noise(100, "Pink").set(O1_Level=0).f1("BP 12", 800, 70, 0, 0, 0).f2(50, 1500, 60, 0, 0, "Serial")
 .amp(2000, 1000, 100, 3000).lfo(1, "Smooth", 0.1).lfo(2, "Smooth", 0.13).voice(spread=90)
 .mod("LFO 1", "F1 Cutoff", 60).mod("LFO 2", "F2 Cutoff", 60).mod("LFO 2", "Pan", 60).mod("Aftertouch", "F1 Reso", 20)
 .pre("Flanger", 0.05, 50, 50, 50, 30).reverb("Cloud", 10.0, 30, 50, 50)
 .macros(bright=("F1 Cutoff", 50), wave=("F2 Morph", 60)))

(P("FX Broken Radio").osc(1, ["Crush 4", "Crush 8", "Grit"]).mut(1, "FM Linear", 30, 1.0, "Noise")
 .f1("BP 12", 1500, 50).amp(5, 500, 80, 300).lfo(1, "S&H", 8.0).voice(spread=30)
 .mod("LFO 1", "O1 Scan", 70).mod("LFO 1", "F1 Cutoff", 30).mod("Mod Wheel", "M1 Depth", 50)
 .post("Lo-Fi", depth=60, amount=40, tone=60, mix=70).delay("Tape", "1/8.", 45, 40, 25)
 .macros(fx=("PostFX Mix", 30)))

(P("FX Alien Comms").osc(1, "Sine").mut(1, "FM Linear", 40, 7.13).osc(2, "Triangle", coarse=-5, level=0).ring(50)
 .f1("LP 12", 6000, 30).amp(10, 800, 60, 600).lfo(1, "S&H", 6.0).lfo(2, "Sine", 0.4).voice(spread=70)
 .mod("LFO 1", "O1 Pitch", 30).mod("LFO 2", "M1 Depth", 40).mod("LFO 1", "Pan", 50)
 .pre("Flanger", 0.3, 60, 60, 40, 40).delay("Ping-Pong", "1/16T", 50, 60, 25).reverb("Hall", 3.0, 20, 60, 30)
 .macros(char=("M1 Depth", 50)))

(P("FX Tape Loops").osc(1, ["Hollow", "Choir", "Glass"]).osc(2, "Sine", coarse=12, fine=-10, level=30)
 .f1("LP 12", 3500, 10).amp(200, 800, 80, 1500).env(3, 1, 2500, 0, 1000, loop=True).voice(spread=60)
 .mod("Env 3", "O1 Scan", 100).mod("Random", "Pitch", 0.3)
 .post("Lo-Fi", depth=20, amount=5, tone=55, mix=40).delay("Tape", "1/4.", 65, 40, 40).reverb("Hall", 3.0, 30, 45, 30)
 .macros())

(P("FX Metal Storm").osc(1, ["Metal", "Rough"]).mut(1, "Phase Diff", 50).noise(20, "White")
 .f1("Notch", 800, 30).amp(1500, 1500, 100, 3000).lfo(3, "Triangle", 0.11).lfo(4, "Smooth", 0.3)
 .voice(spread=90).mod("LFO 3", "F1 Cutoff", 70).mod("LFO 4", "M1 Depth", 40).mod("LFO 4", "O1 Scan", 60)
 .pre("Phaser", 0.2, 60, 50, 50, 40).delay("Ping-Pong", "1/4.", 50, 50, 25).reverb("Cloud", 9.0, 40, 50, 45)
 .macros(char=("M1 Depth", 50)))

# ============================================================================== PERCUSSION (5)
(P("PC Synth Kick").osc(1, "Sine").voice("Poly", spread=0).f1("LP 12", 5000)
 .amp(1, 400, 0, 200, curve=-40).env(3, 1, 80, 0, 50, curve=-70)
 .mod("Env 3", "Pitch", 36).mod("Velocity", "Pitch", 5).post("Distortion", depth=20, tone=50, mix=30)
 .macros(char=("Pitch", 10)))

(P("PC FM Tom").osc(1, "Sine").mut(1, "FM Linear", 25, 1.4).f1("LP 12", 6000)
 .amp(1, 500, 0, 300, vel=60, curve=-30).env(3, 1, 200, 0, 100, curve=-50).voice(spread=40)
 .mod("Env 3", "Pitch", 20).mod("Env 3", "M1 Depth", 40).reverb("Room", 1.0, 5, 55, 15)
 .macros(char=("M1 Depth", 50)))

(P("PC Noise Snare").osc(1, "Triangle", coarse=12).noise(70, "White", 100).f2(80, 2500, 20, 0, 0, "Parallel")
 .f1("LP 12", 4000).amp(1, 250, 0, 150, vel=60, curve=-40).env(3, 1, 60, 0, 40)
 .voice(spread=10).mod("Env 3", "Pitch", 20).mod("Velocity", "F2 Cutoff", 30)
 .reverb("Plate", 1.2, 5, 60, 20)
 .macros(wave=("Noise Level", 40)))

(P("PC Metal Hat").noise(60, "White").set(O1_Level=0).osc(2, "Metal", coarse=24, level=40).ring(0)
 .f1("HP 12", 7000, 30).amp(1, 120, 0, 80, vel=60, curve=-50).voice(spread=50)
 .mod("Velocity", "F1 Cutoff", 20).mod("Mod Wheel", "F1 Cutoff", -30)
 .reverb("Room", 0.8, 0, 70, 10)
 .macros())

(P("PC Clap Zap").noise(100, "Pink").set(O1_Level=0).f1("BP 12", 1200, 40).amp(1, 200, 0, 200, hold=20, vel=50)
 .env(3, 1, 40, 0, 30, loop=True).voice(spread=30).mod("Env 3", "Amp", 60).mod("Velocity", "F1 Cutoff", 20)
 .reverb("Plate", 1.5, 10, 60, 25)
 .macros())


# ============================================================================== FROM THE DEMO RECORDING (20)
# One program per section of a 20-section synth demo (asm-hydrasynth.wav, analysed for level, onsets,
# pitch range, brightness, noise, odd/even harmonics, stereo width and tails; the demo runs at about
# 117 BPM). New Chimera patches in the spirit of each section, not copies of the originals.

# 01 (9-57 s): slow, dark chord pad; ~1 s attack, 0.5 Hz movement, fairly narrow
(P("PD Dusk Chords").osc(1, ["Soft Saw", "Saw", "Dark"], scan=20).osc(2, "Saw", fine=-8, level=70)
 .f1("Ladder 24", 520, 20, 15, 15, 30).amp(950, 1500, 90, 1800, vel=20).env(2, 1200, 2500, 50, 1500)
 .lfo(1, "Sine", 0.5).voice(spread=30)
 .mod("LFO 1", "F1 Cutoff", 8).mod("LFO 1", "O1 Scan", 25).mod("Aftertouch", "F1 Cutoff", 25)
 .pre("Ensemble", 0.35, 40, 0, 45, 30).reverb("Hall", 3.5, 25, 45, 28)
 .macros())

# 02 (63-115 s): 16th-note plucks over held chords, quick decay, bell ticks on top
(P("AR Pluck Lattice").osc(1, ["PD Reso", "Glass"]).osc(2, "Sine", coarse=12, level=30)
 .f1("LP 12", 3200, 20, 0, 45, 50).amp(1, 480, 15, 250, vel=50).env(2, 1, 260, 0, 150).voice(spread=55)
 .arp("Up", "1/16", 3, 55).mod("Env 2", "O1 Scan", 70).mod("Velocity", "F1 Cutoff", 25)
 .delay("Ping-Pong", "1/8.", 40, 55, 28).reverb("Hall", 2.5, 20, 55, 25)
 .macros())

# 03 (118-170 s): huge detuned drone, bright and slightly noisy, filter closing over the first seconds
(P("FX Saw Swarm").osc(1, "Saw").mut(1, "Wav Stack", 65, 6).osc(2, "Dbl Saw", coarse=-12, fine=6, level=70)
 .noise(12, "Pink").f1("Ladder 24", 1500, 20, 25, 50, 20).env(2, 1, 5000, 20, 3000)
 .amp(300, 1000, 100, 3000).lfo(3, "Smooth", 0.1).voice(spread=80)
 .mod("LFO 3", "M1 Depth", 20).mod("Aftertouch", "F1 Cutoff", 25).mod("Mod Wheel", "M1 Depth", 30)
 .pre("Phaser", 0.1, 40, 30, 50, 25).reverb("Cloud", 6.0, 30, 55, 30)
 .macros(char=("M1 Depth", 40)))

# 04 (176-228 s): chord pad with glimmering high partials sweeping above it
(P("PD Glimmer").osc(1, ["Saw", "Hollow"]).osc(2, ["Glass", "Bell"], coarse=24, level=30)
 .f1("LP 12", 2400, 15, 0, 10, 30).amp(1100, 1500, 90, 2200, vel=20)
 .lfo(1, "Smooth", 0.2).lfo(2, "Sine", 0.13).voice(spread=70)
 .mod("LFO 1", "O2 Level", 40).mod("LFO 2", "O2 Scan", 80).mod("Aftertouch", "O2 Level", 30)
 .pre("Chorus", 0.4, 40, 0, 50, 30).delay("Ping-Pong", "1/4.", 40, 70, 18).reverb("Cloud", 6.0, 30, 65, 35)
 .macros(wave=("O2 Level", 50)))

# 05 (231-260 s): quarter-note pulse with bright, wobbling 16th sparkle
(P("AR Echo Bells").osc(1, "Sine").mut(1, "FM Linear", 18, 3.5).f1("LP 12", 9000)
 .amp(1, 650, 20, 300, vel=50).env(3, 1, 250, 0, 150).lfo(1, "Sine", 5.5).voice(spread=60)
 .arp("Up-Down", "1/16", 2, 55).mod("Env 3", "M1 Depth", 40).mod("LFO 1", "Pitch", 0.4)
 .delay("Ping-Pong", "1/4", 45, 65, 30).reverb("Hall", 2.8, 20, 60, 25)
 .macros(char=("M1 Depth", 50)))

# 06 (264-304 s): brassy chords that swell open and fall back
(P("ST Swell Stabs").osc(1, "Saw").osc(2, "Saw", fine=9, level=85).mut(1, "PW Warp", 10)
 .f1("Ladder 24", 450, 20, 20, 60, 40).amp(250, 900, 80, 450, vel=40).env(2, 500, 1300, 25, 500, curve=-20)
 .voice(spread=55).mod("Velocity", "F1 Cutoff", 25).mod("Aftertouch", "F1 Cutoff", 30)
 .pre("Chorus", 0.5, 30, 0, 50, 20).reverb("Room", 1.6, 10, 55, 20)
 .macros())

# 07 (310-341 s): dotted-eighth stereo sequence, very wide, filter flicker
(P("AR Dotted Gate").osc(1, ["Saw", "Square"]).f1("Ladder 24", 900, 40, 20, 50, 40)
 .amp(1, 400, 45, 150).env(2, 1, 200, 0, 100).lfo(3, "S&H", sync="1/16").voice(spread=90)
 .arp("Played", "1/8", 2, 60).mod("LFO 3", "F1 Cutoff", 25).mod("LFO 3", "Pan", 50)
 .delay("Ping-Pong", "1/8.", 55, 55, 40).reverb("Plate", 1.6, 10, 55, 18)
 .macros())

# 08 (346-362 s): loud, bright, noisy and nearly mono; dives in pitch at the end
(P("BA Noise Ripper").osc(1, ["Saw", "Grit", "Rough"]).osc(2, "Square", coarse=-12, level=60).noise(25, "White")
 .voice("Mono", glide=15, spread=0).f1("Ladder 24", 3500, 30, 70, 20, 30).amp(1, 400, 90, 150)
 .env(2, 1, 300, 40, 120).mod("Mod Wheel", "Pitch", -100).mod("Aftertouch", "O1 Scan", 100).mod("Velocity", "F1 Drive", 30)
 .post("Distortion", depth=65, amount=30, tone=60, mix=60).reverb("Room", 0.7, 0, 45, 6)
 .macros(char=("F1 Drive", 50)))

# 09 (366-385 s): singing lead with slides, long tails
(P("LD Glide Singer").osc(1, ["Saw", "Vowel O", "Vowel A"], scan=30).osc(2, "Saw", fine=7, level=35)
 .voice("Legato", glide=110, spread=0).f1("LP 12", 4500, 15, 10, 15, 40).amp(25, 600, 90, 500)
 .lfo(1, "Sine", 5.2, trig=True).mod("LFO 1", "Pitch", 0.8).mod("Mod Wheel", "O1 Scan", 70).mod("Aftertouch", "Pitch", 2.0)
 .delay("Stereo", "1/4", 45, 50, 28).reverb("Hall", 4.5, 30, 55, 32)
 .macros())

# 10 (391-417 s): pure, steady organ tones, no movement
(P("OR Still Organ").osc(1, ["Organ 2", "Pipe"]).osc(2, "Sine", coarse=12, level=30).osc3("Sine", -12, level=35)
 .f1("LP 12", 6000).amp(40, 200, 100, 350).voice(spread=30)
 .mod("Mod Wheel", "O1 Scan", 100).mod("Aftertouch", "O2 Level", 30)
 .reverb("Hall", 2.5, 20, 50, 18)
 .macros())

# 11 (421-458 s): square-wave 16ths, odd harmonics, wobble around 4 Hz
(P("AR Square Run").osc(1, "Square").mut(1, "PW Orig", 15).f1("LP 12", 2500, 20, 0, 30, 40)
 .amp(1, 250, 30, 120).env(2, 1, 180, 0, 80).lfo(3, "Triangle", 3.9).voice(spread=25)
 .arp("Up", "1/16", 2, 55).mod("LFO 3", "M1 Depth", 25).mod("Velocity", "F1 Cutoff", 20)
 .delay("Stereo", "1/8.", 30, 50, 15).reverb("Room", 1.0, 5, 50, 12)
 .macros(char=("M1 Depth", 40)))

# 12 (463-481 s): drone whose harmonics glide like a formant sweep
(P("FX Vowel Tide").osc(1, ["Vowel A", "Vowel E", "Vowel I", "Vowel O", "Vowel U"]).mut(1, "Harmonic", 25, 6)
 .noise(10, "Pink").f1("Vowel", 300, 45).amp(1500, 1000, 100, 2500).lfo(1, "Triangle", 0.09)
 .lfo(2, "Smooth", 0.06).voice(spread=60)
 .mod("LFO 1", "O1 Scan", 100).mod("LFO 2", "F1 Cutoff", 45).mod("Aftertouch", "M1 Depth", 30)
 .delay("Tape", "1/2", 40, 45, 15).reverb("Cloud", 7.0, 40, 55, 38)
 .macros(bright=("F1 Cutoff", 60)))

# 13 (484-506 s): bright 16ths thrown hard left and right, short notes
(P("AR Ping Sparks").osc(1, ["Pulse 25", "Sync 2.3"]).osc(2, "Saw", coarse=12, fine=6, level=50)
 .f1("LP 12", 11000, 10).amp(1, 320, 20, 150, vel=40)
 .env(2, 1, 200, 0, 80).voice(spread=90)
 .arp("Random", "1/16", 3, 55).mod("Env 2", "O1 Scan", 80).mod("Random", "Pan", 70)
 .delay("Ping-Pong", "1/16", 45, 70, 35).reverb("Plate", 1.4, 5, 65, 18)
 .macros())

# 14 (510-554 s): hollow, odd-harmonic tone sliding between notes
(P("LD Hollow Glide").osc(1, ["Square", "Pipe"]).voice("Legato", glide=200, spread=0)
 .f1("LP 12", 2800, 10, 0, 0, 40).amp(30, 400, 95, 400).lfo(1, "Sine", 4.8, trig=True)
 .mod("Aftertouch", "O1 Scan", 60).mod("LFO 1", "Pitch", 0.5)
 .reverb("Hall", 2.2, 20, 50, 18)
 .macros())

# 15 (557-576 s): repeating note with a metallic chirp on every hit
(P("PL Metal Tick").osc(1, "Triangle").osc(2, "Sine", coarse=31, level=0).ring(60)
 .f1("LP 12", 7000, 10).amp(1, 500, 30, 250, vel=50).env(3, 1, 60, 0, 40, curve=-50).voice(spread=40)
 .mod("Env 3", "Ring Level", 60).mod("Env 3", "O2 Pitch", 20).mod("Velocity", "Ring Level", 20)
 .delay("Ping-Pong", "1/8.", 45, 60, 25).reverb("Room", 1.2, 5, 60, 15)
 .macros(wave=("Ring Level", 40)))

# 16 (582-606 s): dark, plucked 16th bass sequence
(P("BA Dark Sixteens").osc(1, "Saw").osc(2, "Square", coarse=-12, level=55).voice("Mono", spread=0)
 .f1("Ladder 24", 260, 45, 30, 40, 30).amp(1, 220, 30, 80).env(2, 1, 160, 0, 70, curve=-30)
 .arp("Played", "1/16", 1, 60).mod("Velocity", "F1 Cutoff", 25).mod("Aftertouch", "F1 Reso", 20)
 .post("Distortion", depth=20, tone=45, mix=25).delay("Ping-Pong", "1/8.", 25, 40, 10)
 .macros(char=("F1 Drive", 50)))

# 17 (612-619 s): bright FM noise bursts with falling partials
(P("FX FM Burst").osc(1, "Sine").mut(1, "FM Linear", 80, 7.13).mut(2, "FM Linear", 30, 1.0, "Noise")
 .noise(20, "White").f1("LP 12", 12000, 20).amp(1, 700, 0, 500).env(3, 1, 600, 0, 300, curve=-40)
 .voice(spread=90).mod("Env 3", "Pitch", 40).mod("Env 3", "M1 Depth", 60).mod("Random", "Pan", 60)
 .delay("Ping-Pong", "1/16", 45, 60, 25).reverb("Plate", 1.8, 10, 65, 22)
 .macros(char=("M1 Depth", 50)))

# 18 (626-640 s): plucked attack, then a held tone with vibrato
(P("LD Vibrato Pluck").osc(1, ["PD Saw", "Soft Saw"]).voice("Legato", glide=30, spread=0)
 .f1("LP 12", 3500, 15, 0, 35, 40).amp(1, 500, 55, 500).env(2, 1, 400, 20, 300)
 .lfo(1, "Sine", 4.9, trig=True).mod("LFO 1", "Pitch", 0.7).mod("Env 2", "O1 Scan", 60).mod("Aftertouch", "Pitch", 1.0)
 .delay("Stereo", "1/4", 35, 55, 20).reverb("Hall", 2.0, 20, 55, 20)
 .macros())

# 19 (644-660 s): bright noisy pad, rhythmically gated
(P("PD Gated Noise").osc(1, "Saw").mut(1, "Wav Stack", 40, 4).noise(35, "White")
 .f1("LP 12", 6000, 20).amp(5, 400, 100, 150).lfo(3, "Square", sync="1/8", trig=True).voice(spread=70)
 .mod("LFO 3", "Amp", -90).mod("Mod Wheel", "Noise Level", 30).mod("Aftertouch", "F1 Cutoff", 20)
 .delay("Ping-Pong", "1/8.", 30, 60, 18).reverb("Hall", 2.5, 15, 60, 22)
 .macros(motion=("LFO3 Rate", 50)))

# 20 (664-670 s): hard, mono, piano-like plucks whose highs die first
(P("KY Mono Clav").osc(1, ["PD Saw", "Square"]).voice(spread=0)
 .f1("Ladder 24", 700, 15, 15, 65, 50).amp(1, 1100, 0, 300, vel=60, curve=-30).env(2, 1, 350, 0, 200)
 .mod("Velocity", "F1 Cutoff", 30).mod("Velocity", "O1 Scan", 40)
 .reverb("Room", 0.8, 5, 50, 8)
 .macros())


assert len(PRESETS) == 120, len(PRESETS)
assert len({p.name for p in PRESETS}) == 120, "duplicate names"


# ------------------------------------------------------------------------------ levels and output
def main():
    levels = {}
    lp = os.path.join(ROOT, "build", "levels.json")
    if os.path.isfile(lp) and "--no-levels" not in sys.argv:
        levels = json.load(open(lp))
    out = ["// Generated by tools/make_presets.py - do not edit by hand.",
           "// %d programs: (parameter name, plain value) on top of the defaults." % len(PRESETS),
           "#pragma once", "",
           "struct PresetValue { const char* name; float value; };",
           "struct PresetDef { const char* name; int count; const PresetValue* values; };", ""]
    changed = 0
    for i, p in enumerate(PRESETS):
        vals = {k: plain(k, v) for k, v in p.v.items()}
        vol = vals.get("Volume", -6.0)
        lv = levels.get(p.name)
        if lv:
            # loudest 300 ms of the 8-note test chord at -17 dB RMS (one-note mono patches at -19),
            # with 3 dB of peak headroom
            target = -19.0 if lv.get("mono") else -17.0
            gain = target - lv["loud"]
            if p.name.startswith("PC "):   # percussion: level the hit's peak instead
                gain = -6.0 - lv["peak"]
            gain = min(gain, -3.0 - lv["peak"])
            new = max(-30.0, min(6.0, round(lv["vol"] + gain, 1)))
            if new >= 6.0: print("  %s: at +6 dB Volume, still %.1f dB short" % (p.name, lv["vol"] + gain - 6.0))
            if abs(new - vol) > 0.05:
                changed += 1
            vol = new
        vals["Volume"] = vol
        out.append("static const PresetValue kP%03d[] = {" % i)
        for k, v in vals.items():
            out.append('    { "%s", %sf },' % (k, repr(float(v))))
        out.append("};")
    out.append("")
    out.append("static const PresetDef kPresets[] = {")
    for i, p in enumerate(PRESETS):
        out.append('    { "%s", %d, kP%03d },' % (p.name, len(p.v) + (0 if "Volume" in p.v else 1), i))
    out.append("};")
    out.append("static constexpr int kNumPresets = %d;" % len(PRESETS))
    open(os.path.join(ROOT, "src", "presets_gen.h"), "w").write("\n".join(out) + "\n")
    print("wrote src/presets_gen.h: %d programs%s" % (len(PRESETS), ", %d volumes levelled" % changed if levels else ""))


if __name__ == "__main__":
    main()
