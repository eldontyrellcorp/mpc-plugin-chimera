#!/usr/bin/env python3
"""make_skin.py - draws Chimera's touch UI for the MPC and writes it to skins/.

    python3 tools/make_skin.py            (after a native build: it reads build/params.json)

Writes skins/TUI.json, skins/Q-Links.json and every image they use, plus preview/*.png (each page
at the default values, to check the layout without an MPC).

The look follows the big wavetable/mutation polysynths of the 2020s: a black panel, a wide OLED
screen with a violet-to-blue title bar, rubber knobs with lit rings, a row of module buttons with
LEDs. The artwork is drawn here from scratch; no maker's name or logo.

A page has 16 controls, one per Q-Link, in four rows of four (Bank Direction RowTopDown):
  rows 1-2  the screen: 8 parameter boxes, each with the parameter's live name, value and a bar
            (wave selections show the selected wave's shape instead of a bar)
  rows 3-4  the 8 knobs under the screen, in one row (left four = row 3, right four = row 4)
The button strip at the bottom mirrors the MPC's 7 page buttons (GROUPS): HOME, OSC, FILTER, ENV,
LFO, MOD, FX. A button holds up to four sub-pages; pressing it again shows the next one, and the
dots under it show which sub-page is up.

Needs Pillow. Format reference: docs/ui-reference.md of the MPC Plugin SDK.
"""

import json
import math
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "skins")
PREVIEW = os.path.join(ROOT, "preview")
SS = 3                                    # supersampling of everything drawn here
W, H = 1280, 628

# ------------------------------------------------------------------------------------------ geometry
BEZEL = (14, 8, 1266, 326)                # screen frame
SCR = (26, 18, 1254, 316)                 # the glass
HEAD_H = 32
BOX_X = [SCR[0] + 6 + i * 305 for i in range(4)]
BOX_W = 298
BOX_Y = [SCR[1] + HEAD_H + 8, SCR[1] + HEAD_H + 8 + 125]
BOX_H = 119
KNOB_Y = 340                              # knob row cells
KNOB_CELL_W = 154
KNOB_X = [18 + i * KNOB_CELL_W + (8 if i >= 4 else 0) for i in range(8)]
KNOB_CELL_H = 196
KNOB_SIZE = 112                           # film strip frame
KNOB_TOP = 28                             # inside a cell
FRAMES = 101
MOD_Y = 552                               # module-button strip
THUMB_W, THUMB_H = 132, 62

# ------------------------------------------------------------------------------------------ colours
PANEL = (14, 14, 17)
PANEL2 = (24, 24, 29)
SILK = (214, 214, 222)
SILK_DIM = (120, 120, 132)
GLASS = (3, 4, 10)
VIOLET = (138, 76, 255)
BLUE = (40, 140, 255)
CYAN = (90, 210, 255)
OLED_TEXT = "ffffffff"
OLED_NAME = "ffb4a8ff"
BAR_BG = "ff141626"
BAR_OUT = "ff2c3050"
BAR_VAL = "ff8a4cff"


def argb(rgb, a=255):
    return "%02x%02x%02x%02x" % (a, rgb[0], rgb[1], rgb[2])


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


# ------------------------------------------------------------------------------------------ fonts
FONTS = {
    "bold": "/usr/share/fonts/truetype/roboto/unhinted/RobotoCondensed-Bold.ttf",
    "medium": "/usr/share/fonts/truetype/roboto/unhinted/RobotoCondensed-Medium.ttf",
}
for k, p in FONTS.items():
    if not os.path.isfile(p):
        FONTS[k] = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
_fonts = {}


def font(size, kind="bold"):
    key = (size, kind)
    if key not in _fonts:
        _fonts[key] = ImageFont.truetype(FONTS[kind], size)
    return _fonts[key]


def text(d, xy, s, size, fill, kind="bold", anchor="la", spacing=0.0):
    f = font(int(size * SS), kind)
    x, y = xy[0] * SS, xy[1] * SS
    if not spacing:
        d.text((x, y), s, font=f, fill=fill, anchor=anchor)
        return
    widths = [d.textlength(c, font=f) for c in s]
    total = sum(widths) + spacing * SS * (len(s) - 1)
    if anchor[0] == "m":
        x -= total / 2
    elif anchor[0] == "r":
        x -= total
    for c, w in zip(s, widths):
        d.text((x, y), c, font=f, fill=fill, anchor="l" + anchor[1])
        x += w + spacing * SS


def canvas(w, h, fill=(0, 0, 0, 0)):
    return Image.new("RGBA", (w * SS, h * SS), fill)


def down(img):
    return img.resize((img.width // SS, img.height // SS), Image.LANCZOS)


def rr(d, box, r, fill=None, outline=None, width=1):
    x0, y0, x1, y1 = [v * SS for v in box]
    d.rounded_rectangle((x0, y0, x1, y1), radius=r * SS, fill=fill, outline=outline, width=max(1, int(width * SS)))


def hgrad(w, h, left, right):
    g = Image.new("RGBA", (w, 1))
    for x in range(w):
        g.putpixel((x, 0), mix(left, right, x / max(1, w - 1)) + (255,))
    return g.resize((w, h))


def vgrad(w, h, top, bottom):
    g = Image.new("RGBA", (1, h))
    for y in range(h):
        g.putpixel((0, y), mix(top, bottom, y / max(1, h - 1)) + (255,))
    return g.resize((w, h))


# ------------------------------------------------------------------------------------------ pages
# (tab name, module button caption, 8 screen parameters, 8 knob parameters); None = empty
def pages():
    P = []
    P.append(("HOME", "HOME", ["Macro %d" % i for i in range(1, 9)],
              ["Volume", "Glide", "F1 Cutoff", "F1 Reso", "F1 Env", "Amp Attack", "Amp Release", "Rev Mix"]))
    P.append(("VOICE", "VOICE", ["Voice Mode", "Voices", "Bend Range", "HQ Osc", "Arp On", "Arp Mode", "Arp Div", "Arp Octaves"],
              ["Volume", "Glide", "Spread", "Amp Vel", "Arp Gate", "Arp Swing", "Arp Hold", None]))
    for o in (1, 2):
        m = 1 if o == 1 else 3
        P.append(("OSC %d" % o, "OSC %d" % o, ["O%d Wave %d" % (o, i) for i in range(1, 9)],
                  ["O%d Slots" % o, "O%d Scan" % o, "O%d Coarse" % o, "O%d Fine" % o,
                   "O%d Level" % o, "O%d Route" % o, "M%d Depth" % m, "M%d Depth" % (m + 1)]))
    for o, (a, b) in ((1, (1, 2)), (2, (3, 4))):
        P.append(("MUTANT %d-%d" % (a, b), "MUT %d-%d" % (a, b),
                  ["M%d Mode" % a, "M%d Source" % a, "M%d Mode" % b, "M%d Source" % b,
                   "O%d Coarse" % o, "O%d Fine" % o, "O%d Slots" % o, "HQ Osc"],
                  ["M%d Depth" % a, "M%d Ratio" % a, "M%d Wet" % a, "O%d Scan" % o,
                   "M%d Depth" % b, "M%d Ratio" % b, "M%d Wet" % b, "O%d Level" % o]))
    P.append(("MIXER", "MIXER", ["O3 Wave", "O3 Coarse", "O3 Fine", "Noise Type", "O1 Route", "O2 Route", "O3 Route", "Ring Route"],
              ["O1 Level", "O2 Level", "O3 Level", "Ring Level", "Noise Level", "Noise Route", "Spread", "Volume"]))
    P.append(("FILTERS", "FILTER", ["F1 Type", "Routing", "F1 Key", "F2 Key", "Env2 Attack", "Env2 Decay", "Env2 Sust", "Env2 Rel"],
              ["F1 Cutoff", "F1 Reso", "F1 Drive", "F1 Env", "F2 Morph", "F2 Cutoff", "F2 Reso", "F2 Env"]))
    P.append(("ENV 1-2", "ENV 1-2", ["Amp Delay", "Amp Hold", "Amp Curve", "Amp Vel", "Env2 Delay", "Env2 Hold", "Env2 Curve", None],
              ["Amp Attack", "Amp Decay", "Amp Sustain", "Amp Release", "Env2 Attack", "Env2 Decay", "Env2 Sust", "Env2 Rel"]))
    P.append(("ENV 3-4", "ENV 3-4", ["Env3 Delay", "Env3 Hold", "Env3 Curve", "Env3 Loop", "Env4 Delay", "Env4 Hold", "Env4 Curve", "Env4 Loop"],
              ["Env3 Attack", "Env3 Decay", "Env3 Sust", "Env3 Rel", "Env4 Attack", "Env4 Decay", "Env4 Sust", "Env4 Rel"]))
    P.append(("LFO", "LFO", ["LFO1 Shape", "LFO1 Sync", "LFO2 Shape", "LFO2 Sync", "LFO3 Shape", "LFO3 Sync", "LFO4 Shape", "LFO4 Sync"],
              ["LFO1 Rate", "LFO1 Trig", "LFO2 Rate", "LFO2 Trig", "LFO3 Rate", "LFO3 Trig", "LFO4 Rate", "LFO4 Trig"]))
    for g in range(4):
        s0 = 4 * g + 1
        scr = []
        for s in range(s0, s0 + 4):
            scr += ["Mod%d Src" % s, "Mod%d Dest" % s]
        scr = scr[0:2] + scr[2:4] + scr[4:6] + scr[6:8]
        macros = ["Macro %d" % i for i in ((1, 2, 3, 4) if g % 2 == 0 else (5, 6, 7, 8))]
        P.append(("MOD %d-%d" % (s0, s0 + 3), "MOD %d-%d" % (s0, s0 + 3), scr,
                  ["Mod%d Amt" % s for s in range(s0, s0 + 4)] + macros))
    P.append(("FX", "FX", ["PreFX Type", "PreFX Rate", "PreFX Amount", "PreFX Tone", "PostFX Type", "PostFX Rate", "PostFX Amount", "PostFX Tone"],
              ["PreFX Depth", "PreFX Mix", "Dly Mix", "Rev Mix", "PostFX Depth", "PostFX Mix", "Volume", None]))
    P.append(("DELAY REVERB", "DLY-REV", ["Dly Type", "Dly Sync", "Dly Fdbk", "Dly Mix", "Rev Type", "Rev Time", "Rev Mix", "Volume"],
              ["Dly Time", "Dly Fdbk", "Dly Tone", "Dly Mix", "Rev Time", "Rev Predly", "Rev Tone", "Rev Mix"]))
    return P


# The 7 buttons under the screen and the pages each one holds, in order: pressing a button again
# moves to its next sub-page (fnKeySubIndex). Tab names as in pages().
GROUPS = [
    ("HOME",   ["HOME", "VOICE"]),
    ("OSC",    ["OSC 1", "MUTANT 1-2", "OSC 2", "MUTANT 3-4"]),
    ("FILTER", ["MIXER", "FILTERS"]),
    ("ENV",    ["ENV 1-2", "ENV 3-4"]),
    ("LFO",    ["LFO"]),
    ("MOD",    ["MOD 1-4", "MOD 5-8", "MOD 9-12", "MOD 13-16"]),
    ("FX",     ["FX", "DELAY REVERB"]),
]


def grouped(P):
    """The pages in button order, each with (button index, sub-page index, sub-pages on its button)."""
    by_name = {p[0]: p for p in P}
    out = []
    for g, (_btn, names) in enumerate(GROUPS):
        for s, n in enumerate(names):
            out.append((by_name[n], g, s, len(names)))
    assert sorted(x[0][0] for x in out) == sorted(by_name), "every page in exactly one group"
    assert all(len(n) <= 8 for _b, n in GROUPS), "at most 8 sub-pages per button"
    return out


PROGRAM_QLINKS = ["Macro %d" % i for i in range(1, 9)] + ["F1 Cutoff", "F1 Reso", "F1 Env", "Amp Attack",
                                                          "Amp Release", "Dly Mix", "Rev Mix", "Volume"]


def is_wave(name):
    return name is not None and (name.startswith(("O1 Wave", "O2 Wave")) or name == "O3 Wave")


# ------------------------------------------------------------------------------------------ artwork
def panel_background(group, sub, nsub, tab_name, knob_names):
    img = Image.new("RGBA", (W * SS, H * SS), PANEL + (255,))
    # a faint vertical sheen on the panel
    img.alpha_composite(vgrad(W * SS, H * SS, (22, 22, 27), (10, 10, 12)))
    d = ImageDraw.Draw(img)

    # --- screen bezel and glass
    rr(d, BEZEL, 12, fill=(30, 30, 36), outline=(52, 52, 60), width=1.5)
    rr(d, (BEZEL[0] + 5, BEZEL[1] + 5, BEZEL[2] - 5, BEZEL[3] - 5), 9, fill=(8, 8, 12))
    rr(d, SCR, 6, fill=GLASS + (255,))
    # title bar: violet to blue
    hx0, hy0, hx1 = SCR[0] + 6, SCR[1] + 5, SCR[2] - 6
    bar = hgrad((hx1 - hx0) * SS, (HEAD_H - 6) * SS, VIOLET, BLUE)
    m = Image.new("L", bar.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, bar.width - 1, bar.height - 1), radius=4 * SS, fill=255)
    img.paste(bar, (hx0 * SS, hy0 * SS), m)
    d = ImageDraw.Draw(img)
    cy = hy0 + (HEAD_H - 6) / 2
    btn = GROUPS[group][0]
    title = btn if tab_name == btn else "%s  \u00b7  %s" % (btn, tab_name)
    text(d, (hx0 + 12, cy), title, 19, (255, 255, 255), anchor="lm", spacing=1.2)
    text(d, (hx1 - 12, cy), "CHIMERA", 17, (255, 255, 255), kind="medium", anchor="rm", spacing=3.0)
    if nsub > 1:
        text(d, (hx1 - 120, cy), "%d / %d" % (sub + 1, nsub), 15, (230, 230, 255), kind="medium", anchor="rm")
    # thin separator between the two screen rows / four columns
    for r in range(2):
        for c in range(4):
            x, y = BOX_X[c], BOX_Y[r]
            rr(d, (x, y, x + BOX_W, y + BOX_H), 5, fill=(9, 10, 20), outline=(34, 36, 62), width=1)
    # glass reflection
    gl = Image.new("RGBA", img.size, (0, 0, 0, 0))
    gd = ImageDraw.Draw(gl)
    gd.polygon([(SCR[0] * SS, SCR[1] * SS), (int(SCR[0] + 420) * SS, SCR[1] * SS),
                (int(SCR[0] + 260) * SS, SCR[3] * SS), (SCR[0] * SS, SCR[3] * SS)], fill=(255, 255, 255, 7))
    img.alpha_composite(gl)
    d = ImageDraw.Draw(img)

    # --- knob section: two plates of four
    for g in range(2):
        x0 = KNOB_X[4 * g] - 4
        x1 = KNOB_X[4 * g + 3] + KNOB_CELL_W + 4
        rr(d, (x0, KNOB_Y - 4, x1, KNOB_Y + KNOB_CELL_H), 10, fill=PANEL2 + (255,), outline=(40, 40, 48), width=1)
    for i, name in enumerate(knob_names):
        if name is None:
            continue
        x = KNOB_X[i]
        text(d, (x + KNOB_CELL_W / 2, KNOB_Y + 14), name.upper(), 15, SILK, anchor="mm", spacing=0.6)
        # scale ticks around the knob
        cx, cy = x + KNOB_CELL_W / 2, KNOB_Y + KNOB_TOP + KNOB_SIZE / 2
        for t in range(11):
            a = math.radians(225 - 270 * t / 10)
            r0, r1 = KNOB_SIZE / 2 + 2, KNOB_SIZE / 2 + (7 if t in (0, 5, 10) else 5)
            d.line(((cx + r0 * math.cos(a)) * SS, (cy - r0 * math.sin(a)) * SS,
                    (cx + r1 * math.cos(a)) * SS, (cy - r1 * math.sin(a)) * SS), fill=SILK_DIM, width=int(1.4 * SS))

    # --- module buttons
    n = len(GROUPS)
    bw = (W - 36) / n
    d.line((18 * SS, (MOD_Y - 6) * SS, (W - 18) * SS, (MOD_Y - 6) * SS), fill=(46, 46, 54), width=SS)
    for i, (cap, names) in enumerate(GROUPS):
        x = 18 + i * bw
        on = i == group
        bx0, by0, bx1, by1 = x + 10, MOD_Y + 6, x + bw - 10, MOD_Y + 40
        rr(d, (bx0, by0 + 2, bx1, by1 + 2), 6, fill=(4, 4, 6))
        rr(d, (bx0, by0, bx1, by1), 6, fill=(48, 48, 56) if not on else (60, 52, 84), outline=(70, 70, 80), width=1)
        # LED
        lx, ly = (bx0 + bx1) / 2, by0 + 7
        if on:
            glow = Image.new("RGBA", img.size, (0, 0, 0, 0))
            ImageDraw.Draw(glow).ellipse(((lx - 14) * SS, (ly - 9) * SS, (lx + 14) * SS, (ly + 9) * SS), fill=VIOLET + (150,))
            img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(6 * SS)))
            d = ImageDraw.Draw(img)
        d.rounded_rectangle(((lx - 11) * SS, (ly - 2) * SS, (lx + 11) * SS, (ly + 2) * SS), radius=2 * SS,
                            fill=(200, 160, 255) if on else (30, 26, 40))
        text(d, ((bx0 + bx1) / 2, by1 - 11), cap, 14, SILK if on else SILK_DIM, anchor="mm", spacing=1.0)
        # one dot per sub-page under the button; the page on screen is lit
        k = len(names)
        if k > 1:
            for j in range(k):
                dx = (bx0 + bx1) / 2 + (j - (k - 1) / 2) * 14
                lit = on and j == sub
                d.ellipse(((dx - 3.2) * SS, (by1 + 10 - 3.2) * SS, (dx + 3.2) * SS, (by1 + 10 + 3.2) * SS),
                          fill=(200, 160, 255) if lit else ((110, 100, 140) if on else (60, 58, 70)))
    return img


def knob_strip(path, bipolar):
    """A black rubber knob with a white pointer inside a ring of lit segments, FRAMES frames."""
    S = KNOB_SIZE
    strip = Image.new("RGBA", (S, S * FRAMES), (0, 0, 0, 0))
    base = canvas(S, S)
    d = ImageDraw.Draw(base)
    c = S / 2
    # knob body: shadow, skirt, cap
    sh = canvas(S, S)
    ImageDraw.Draw(sh).ellipse(((c - 34) * SS, (c - 30) * SS, (c + 36) * SS, (c + 40) * SS), fill=(0, 0, 0, 200))
    base.alpha_composite(sh.filter(ImageFilter.GaussianBlur(4 * SS)))
    d = ImageDraw.Draw(base)
    d.ellipse(((c - 35) * SS, (c - 35) * SS, (c + 35) * SS, (c + 35) * SS), fill=(22, 22, 26), outline=(58, 58, 66), width=SS)
    for k in range(36):   # knurled skirt
        a = 2 * math.pi * k / 36
        d.line(((c + 31 * math.cos(a)) * SS, (c + 31 * math.sin(a)) * SS, (c + 35 * math.cos(a)) * SS, (c + 35 * math.sin(a)) * SS),
               fill=(40, 40, 46), width=SS)
    cap = vgrad(56 * SS, 56 * SS, (52, 52, 60), (18, 18, 22))
    m = Image.new("L", cap.size, 0)
    ImageDraw.Draw(m).ellipse((0, 0, cap.width - 1, cap.height - 1), fill=255)
    base.paste(cap, (int((c - 28) * SS), int((c - 28) * SS)), m)
    ring_r0, ring_r1 = 44, 52
    segs = 31
    for f in range(FRAMES):
        v = f / (FRAMES - 1)
        img = base.copy()
        d = ImageDraw.Draw(img)
        lit = Image.new("RGBA", img.size, (0, 0, 0, 0))
        ld = ImageDraw.Draw(lit)
        for k in range(segs):
            t = k / (segs - 1)
            a = math.radians(225 - 270 * t)
            if bipolar:
                on = (v >= 0.5 and 0.5 <= t <= v + 1e-6) or (v < 0.5 and v - 1e-6 <= t <= 0.5)
            else:
                on = t <= v + 1e-6 and v > 0.004
            col = mix(VIOLET, BLUE, t) if on else (34, 32, 44)
            p0 = (c + ring_r0 * math.cos(a), c - ring_r0 * math.sin(a))
            p1 = (c + ring_r1 * math.cos(a), c - ring_r1 * math.sin(a))
            (ld if on else d).line((p0[0] * SS, p0[1] * SS, p1[0] * SS, p1[1] * SS), fill=col + (255,), width=int(3.2 * SS))
        img.alpha_composite(lit.filter(ImageFilter.GaussianBlur(2.5 * SS)))
        img.alpha_composite(lit)
        d = ImageDraw.Draw(img)
        a = math.radians(225 - 270 * v)
        d.line(((c + 10 * math.cos(a)) * SS, (c - 10 * math.sin(a)) * SS, (c + 27 * math.cos(a)) * SS, (c - 27 * math.sin(a)) * SS),
               fill=(245, 245, 250), width=int(3.4 * SS))
        strip.paste(down(img), (0, f * S))
    strip.save(path, optimize=True)


def wave_thumbs(path, names):
    """One frame per wave choice: the wave's shape (mip 0 of Content/wavetables.bin) on the OLED."""
    raw = open(os.path.join(ROOT, "Content", "wavetables.bin"), "rb").read()
    magic = raw[:4]
    _ver, nwaves, size, mips = struct.unpack("<IIII", raw[4:20])
    assert magic == b"CHWT"
    n = len(names)
    strip = Image.new("RGBA", (THUMB_W, THUMB_H * n), (0, 0, 0, 0))
    for wi in range(n):
        img = canvas(THUMB_W, THUMB_H)
        d = ImageDraw.Draw(img)
        mid = THUMB_H / 2
        d.line((4 * SS, mid * SS, (THUMB_W - 4) * SS, mid * SS), fill=(40, 44, 80, 255), width=SS)
        pts = []
        if wi < nwaves:
            off = 20 + wi * mips * size * 2
            samples = struct.unpack("<%dh" % size, raw[off:off + size * 2])
            for x in range(4, THUMB_W - 4):
                s = samples[int((x - 4) / (THUMB_W - 8) * size) % size] / 32768.0
                pts.append((x * SS, (mid - s * (mid - 6)) * SS))
            col = CYAN
        else:   # user slot: a dashed sine and its number
            for x in range(4, THUMB_W - 4):
                s = math.sin(2 * math.pi * (x - 4) / (THUMB_W - 8))
                pts.append((x * SS, (mid - s * (mid - 12)) * SS))
            col = (200, 150, 255)
        glow = canvas(THUMB_W, THUMB_H)
        ImageDraw.Draw(glow).line(pts, fill=col + (160,), width=int(4 * SS))
        img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(2.5 * SS)))
        d = ImageDraw.Draw(img)
        if wi < nwaves:
            d.line(pts, fill=col + (255,), width=int(1.8 * SS), joint="curve")
        else:
            for k in range(0, len(pts) - 1, 6):
                d.line(pts[k:k + 4], fill=col + (255,), width=int(1.8 * SS))
            text(d, (THUMB_W - 8, 10), "USER", 11, (220, 200, 255), anchor="rm")
        strip.paste(down(img), (0, wi * THUMB_H))
    strip.save(path, optimize=True)


# ------------------------------------------------------------------------------------------ TUI JSON
class O(list):
    """An object as an ordered list of (key, value) pairs: the overlay widgets need two "version" keys."""


def obj(*pairs):
    return O(pairs)


def dumps(o):
    if isinstance(o, O):
        return "{" + ", ".join(json.dumps(k) + ": " + dumps(v) for k, v in o) + "}"
    if isinstance(o, (list, tuple)):
        return "[" + ", ".join(dumps(v) for v in o) + "]"
    return json.dumps(o)


TRANSPARENT = obj(("version", 1), ("focussed", obj(("version", 1), ("colour", "0"), ("image", ""))),
                  ("unfocussed", obj(("version", 1), ("colour", "0"), ("image", ""))))


def bounds(rect, focus="No", invalid="Show", when="Always"):
    return obj(("version", 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", invalid),
               ("whenVisible", when), ("boundsType", "Absolute"), ("bounds", "%g %g %g %g" % tuple(rect)))


def entry(name, typ, data, rect, remap=None, **kw):
    return obj(("version", 2),
               ("componentData", obj(("version", 1), ("name", name), ("type", typ), ("data", data))),
               ("handle remapping", obj(("version", 1), ("map", [obj(("key", k), ("value", v)) for k, v in (remap or [])]))),
               ("bounds", bounds(rect, **kw)))


def action(on, handler, extra=""):
    return obj(("version", 1), ("onAction", on), ("handler", handler), ("handleName", "Data"), ("additionalData", extra))


def component(children, overlay):
    acts = [action("Mouse Down", "Q-Link"), action("Double Click", "Show Overlay", overlay),
            action("Enter Pressed", "Show Overlay", overlay)]
    return obj(("version", 2), ("actions", acts), ("backgroundData", TRANSPARENT), ("ignoreMousePresses", False),
               ("disableCoarseDataWheel", False), ("componentsData", children))


def text_style(height, colour, just, style="SemiBold", case="Original", name="Titillium Web"):
    return obj(("version", 1), ("font", obj(("version", 1), ("name", name), ("style", style), ("height", float(height)))),
               ("colour", colour), ("justification", just), ("case", case))


def label(kind, rect, height, colour, just, style="SemiBold", case="Original"):
    return entry(kind.lower(), "Label", obj(("version", 1), ("textStyle", text_style(height, colour, just, style, case)),
                                            ("type", kind), ("handleName", "Data")), rect)


def focus_ring(w, h, inset=3.0):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "148a4cff"), ("outlineColour", "ffc8b4ff"),
                                       ("backgroundInset", inset), ("outlineThickness", 2.0)),
                 (0, 0, w, h), when="WhenFocussed")


def overlay_component(typ, data_pairs):
    focus_lost = [obj(("version", 1), ("onAction", "Focus Lost"), ("handler", "Focus Lost"), ("handleName", "Focus Lost"), ("additionalData", ""))]
    data = O([data_pairs[0], ("version", 1), ("actions", focus_lost)] + data_pairs[1:])
    dark = obj(("version", 1), ("focussed", obj(("version", 1), ("colour", "ff0b0b10"), ("image", ""))),
               ("unfocussed", obj(("version", 1), ("colour", "ff0b0b10"), ("image", ""))))
    return obj(("version", 2), ("actions", []), ("backgroundData", dark), ("ignoreMousePresses", True), ("disableCoarseDataWheel", False),
               ("componentsData", [entry("overlay", typ, data, (0, 0, 1280, 800))]))


def knob_overlay(polarity):
    return overlay_component("KnobOverlay", [("version", 2), ("overlayType", "Knob With Header"), ("scaleType", "Linear"),
                                             ("polarityType", polarity), ("showMinusSign", True), ("handleName", "Data")])


# ------------------------------------------------------------------------------------------ build
def main():
    params_path = os.path.join(ROOT, "build", "params.json")
    if not os.path.isfile(params_path):
        raise SystemExit("build/params.json is missing: run the SDK's tools/build.py first")
    info = json.load(open(params_path))
    plist = info["params"]
    index = {p["name"]: p["index"] for p in plist}
    by_index = {p["index"]: p for p in plist}
    wave_names = __import__("re").findall(r'^\s+"([^"]+)",', open(os.path.join(ROOT, "src", "wavetable_names.h")).read(), __import__("re").M)

    # bipolar: the ranges centred on 0 (build/params.json holds program 1's values, not the ranges)
    def bipolar(name):
        return name.endswith((" Coarse", " Fine", " Env", " Curve", " Amount", " Amt"))

    def choice_like(name):
        p = by_index[index[name]]
        return p["kind"] in ("choice", "bool") and not is_wave(name)

    P = pages()
    seen = set()
    for _t, _c, scr, knobs in P:
        for n in scr + knobs:
            if n is None:
                continue
            if n not in index:
                raise SystemExit("unknown parameter %r" % n)
            seen.add(n)
    missing = [p["name"] for p in plist if p["name"] not in seen]
    if missing:
        raise SystemExit("not on any page: %s" % ", ".join(missing))
    assert len(P) <= 32

    os.makedirs(OUT, exist_ok=True)
    os.makedirs(PREVIEW, exist_ok=True)
    for d_ in (OUT, PREVIEW):
        for f in os.listdir(d_):
            if f.endswith((".png", ".json")):
                os.remove(os.path.join(d_, f))

    knob_strip(os.path.join(OUT, "knob_uni.png"), False)
    knob_strip(os.path.join(OUT, "knob_bi.png"), True)
    wave_thumbs(os.path.join(OUT, "waves.png"), wave_names)

    defs = {}
    # screen box: name, value, bar
    def screen_box(kind):
        name = "screen_" + kind
        if name in defs:
            return name
        w, h = BOX_W, BOX_H
        ch = [focus_ring(w, h, 2.0),
              label("Name", (14, 6, w - 28, 26), 19, OLED_NAME, "left verticallyCentred", style="SemiBold", case="Upper Case")]
        if kind == "wave":
            ch += [entry("wave", "Image", obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", "waves.png"),
                                              ("numFrames", len(wave_names)), ("handleName", "Data")),
                         (12, 38, THUMB_W, THUMB_H)),
                   label("Value", (THUMB_W + 18, 36, w - THUMB_W - 30, 66), 24, OLED_TEXT, "right verticallyCentred", style="Bold")]
        elif kind == "choice":
            ch += [label("Value", (14, 36, w - 28, 70), 32, OLED_TEXT, "horizontallyCentred verticallyCentred", style="Bold")]
        else:
            ch += [label("Value", (14, 32, w - 28, 50), 32, OLED_TEXT, "horizontallyCentred verticallyCentred", style="Bold"),
                   entry("bar", "Slider", obj(("version", 2), ("sliderType", "ColourBar"), ("direction", "Horizontal"),
                                              ("backgroundColour", BAR_BG), ("outlineColour", BAR_OUT), ("valueColour", BAR_VAL),
                                              ("isBipolar", kind == "bi"), ("handleName", "Data")),
                         (16, 90, w - 32, 12))]
        defs[name] = component(ch, "knob overlay bipolar" if kind == "bi" else "knob overlay")
        return name

    def knob_comp(bi):
        name = "knob_bi" if bi else "knob_uni"
        if name in defs:
            return name
        w, h = KNOB_CELL_W, KNOB_CELL_H - 4
        defs[name] = component([
            focus_ring(w, h, 2.0),
            entry("knob", "Knob", obj(("version", 3), ("knobType", "FilmStrip"), ("filmStrip", name + ".png"), ("numFrames", FRAMES),
                                      ("invert", False), ("dragOrientation", "Vertical"), ("handleName", "Data")),
                  ((w - KNOB_SIZE) // 2, KNOB_TOP, KNOB_SIZE, KNOB_SIZE)),
            label("Value", (6, KNOB_TOP + KNOB_SIZE + 8, w - 12, 30), 21, "ffe8e4ff", "horizontallyCentred verticallyCentred", style="SemiBold"),
        ], "knob overlay bipolar" if bi else "knob overlay")
        return name

    tabs, qmaps, previews = [], [], []
    P = [x[0] for x in grouped(P)]                     # button order
    where = {x[0][0]: x[1:] for x in grouped(P)}       # tab name -> (button, sub-page, sub-pages)
    for tab_i, (tab_name, _cap, scr, knobs) in enumerate(P):
        group, sub, nsub = where[tab_name]
        bg = panel_background(group, sub, nsub, tab_name, knobs)
        bg_name = "page_%02d.png" % (tab_i + 1)
        down(bg).convert("RGB").save(os.path.join(OUT, bg_name), optimize=True)
        children = [entry("panel", "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", bg_name)), (0, 0, W, H))]
        qlinks = {q: -1 for q in range(1, 17)}
        items = []
        for k, n in enumerate(scr):
            if n is None:
                continue
            r, c = divmod(k, 4)
            kind = "wave" if is_wave(n) else "choice" if choice_like(n) else "bi" if bipolar(n) else "uni"
            rect = (BOX_X[c], BOX_Y[r], BOX_W, BOX_H)
            children.append(entry(n, screen_box(kind), obj(("version", 1), ("handleName", "Data")), rect,
                                  remap=[("Data", "Parameter %d" % index[n])], focus="Yes", invalid="Hide"))
            qlinks[13 + c - 4 * r] = index[n]
            items.append(("screen", kind, n, rect))
        for k, n in enumerate(knobs):
            if n is None:
                continue
            r, c = 2 + k // 4, k % 4
            bi = bipolar(n)
            rect = (KNOB_X[k], KNOB_Y, KNOB_CELL_W, KNOB_CELL_H - 4)
            children.append(entry(n + " knob", knob_comp(bi), obj(("version", 1), ("handleName", "Data")), rect,
                                  remap=[("Data", "Parameter %d" % index[n])], focus="Yes", invalid="Hide"))
            qlinks[13 + c - 4 * r] = index[n]
            items.append(("knob", "bi" if bi else "uni", n, rect))
        previews.append(items)
        root = obj(("version", 2), ("actions", []),
                   ("backgroundData", obj(("version", 1), ("focussed", obj(("version", 1), ("colour", argb(PANEL)), ("image", ""))),
                                          ("unfocussed", obj(("version", 1), ("colour", argb(PANEL)), ("image", ""))))),
                   ("ignoreMousePresses", False), ("disableCoarseDataWheel", False), ("componentsData", children))
        qbounds = ["%d %d %d %d" % (BOX_X[0] - 4, BOX_Y[r] - 3, BOX_X[3] + BOX_W - BOX_X[0] + 8, BOX_H + 6) for r in range(2)]
        qbounds += ["%d %d %d %d" % (KNOB_X[4 * g] - 6, KNOB_Y - 6, 4 * KNOB_CELL_W + 12, KNOB_CELL_H + 8) for g in range(2)]
        tabs.append(obj(("version", 1), ("tabName", tab_name), ("fnKeyIndex", group), ("fnKeySubIndex", sub), ("componentDefinition", root),
                        ("qlinkBoundsData", qbounds)))
        qmaps.append(obj(("Tab", group + 1), ("SubTab", sub + 1), ("Bank Direction", "RowTopDown"),
                         ("Q-Links", O([("Q-Link %d" % q, qlinks[q]) for q in range(1, 17)]))))

    defs["knob overlay"] = knob_overlay("Unipolar")
    defs["knob overlay bipolar"] = knob_overlay("Bipolar")
    tui = obj(("pageData", obj(
        ("version", 1),
        ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                     ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs.items()]))),
        ("replacementStrings", []),
        ("info", obj(("version", 1), ("type", "CompleteDescription"))),
        ("tabs", tabs))))
    open(os.path.join(OUT, "TUI.json"), "w").write(dumps(tui) + "\n")
    qfile = obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
                ("Screen Mode Q-Links", obj(("version", 4), ("map", qmaps))),
                ("Program Mode Q-Links", O([("Q-Link %d" % (i + 1), index[n]) for i, n in enumerate(PROGRAM_QLINKS)])))
    open(os.path.join(OUT, "Q-Links.json"), "w").write(dumps(qfile) + "\n")

    make_previews(P, previews, by_index, index, wave_names)
    n_png = len([f for f in os.listdir(OUT) if f.endswith(".png")])
    size = sum(os.path.getsize(os.path.join(OUT, f)) for f in os.listdir(OUT))
    print("skins/: %d tabs, %d components, %d images, %.1f MB; previews in preview/" % (len(tabs), len(defs), n_png, size / 1e6))


# ------------------------------------------------------------------------------------------ previews
def make_previews(P, previews, by_index, index, wave_names):
    """Each page at the default values; the MPC's own text (Titillium) is approximated with Roboto."""
    strips = {k: Image.open(os.path.join(OUT, k + ".png")) for k in ("knob_uni", "knob_bi", "waves")}
    f = lambda s, k="bold": ImageFont.truetype(FONTS[k], s)
    for tab_i, ((tab_name, *_), items) in enumerate(zip(P, previews)):
        img = Image.open(os.path.join(OUT, "page_%02d.png" % (tab_i + 1))).convert("RGBA")
        d = ImageDraw.Draw(img)
        for where, kind, n, (x, y, w, h) in items:
            p = by_index[index[n]]
            v, disp = p["default"], p["display"]
            if where == "screen":
                d.text((x + 14, y + 19), n.upper(), font=f(17, "medium"), fill=(180, 168, 255), anchor="lm")
                if kind == "wave":
                    fr = int(round(v * (len(wave_names) - 1)))
                    img.alpha_composite(strips["waves"].crop((0, fr * THUMB_H, THUMB_W, (fr + 1) * THUMB_H)), (x + 12, y + 38))
                    d.text((x + w - 12, y + 69), disp, font=f(22), fill=(255, 255, 255), anchor="rm")
                elif kind == "choice":
                    d.text((x + w / 2, y + 71), disp, font=f(29), fill=(255, 255, 255), anchor="mm")
                else:
                    d.text((x + w / 2, y + 57), disp, font=f(29), fill=(255, 255, 255), anchor="mm")
                    bx0, by0, bx1 = x + 16, y + 90, x + w - 16
                    d.rectangle((bx0, by0, bx1, by0 + 12), fill=(20, 22, 38), outline=(44, 48, 80))
                    if kind == "bi":
                        mid = (bx0 + bx1) / 2
                        e = bx0 + (bx1 - bx0) * v
                        d.rectangle((min(mid, e), by0 + 1, max(mid, e), by0 + 11), fill=VIOLET)
                    else:
                        d.rectangle((bx0 + 1, by0 + 1, bx0 + 1 + (bx1 - bx0 - 2) * v, by0 + 11), fill=VIOLET)
            else:
                fr = int(round(v * (FRAMES - 1)))
                s = strips["knob_" + kind]
                img.alpha_composite(s.crop((0, fr * KNOB_SIZE, KNOB_SIZE, (fr + 1) * KNOB_SIZE)), (x + (w - KNOB_SIZE) // 2, y + KNOB_TOP))
                d.text((x + w / 2, y + KNOB_TOP + KNOB_SIZE + 23), disp, font=f(19, "medium"), fill=(232, 228, 255), anchor="mm")
        img.convert("RGB").save(os.path.join(PREVIEW, "%02d_%s.png" % (tab_i + 1, tab_name.replace(" ", "_"))))


if __name__ == "__main__":
    main()
