#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""make_skin.py - draws Envoy's touch UI for the MPC into skins/ (and preview/*.png to look at).

    python3 tools/make_skin.py          (after a native build: reads build/params.json)

The look: a compact monosynth's black metal panel. Thin white lines frame the sections, their names in white capitals
over them; black knobs with knurled skirts and a white pointer, white tick scales round them; small rubber keys that
light red; red lights by the waves, the octaves, the destinations and the filter's modes; the programmer's row of
sixteen keys; the left-hand controller (glide, LFO 2, the wheels) and the keyboard. The maker's name, logo and
lettering are not there: ENVOY is drawn in open letters of its own, and the program's name sits where a logo would.

Pages (function keys):
  F1 PANEL         the whole instrument: every control where it is; the sixteen keys are the arpeggiator's rhythm
                   (the playing step of the sequence lights white)
  F2 OSC · MIX, ENV · LFO (F2 again): the sections in rows of four (the four Q-Links)
  F3 ARP, SEQ (F3 again): the arpeggiator and its rhythm; the sequencer's sixteen steps of a page, recording
  F4 MOD, SETTINGS (F4 again): the eight modulation assignments; the settings behind the programmer's keys
  F5 EFFECTS       the four effect slots and their routing

The panel is written in the coordinates of the 1899 x 1040 top view drawing it follows; PANEL maps them, the other
pages place their controls themselves. Needs Pillow. The JSON writer follows Isotope's tools/make_skin.py (same
author); the format: docs/ui-reference.md of the MPC Plugin SDK.
"""

import json
import math
import os
import random

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "skins")
PREVIEW = os.path.join(ROOT, "preview")
SS = 2                       # supersampling of the page pictures
W, H = 1280, 628
KNOB_FRAMES = 127

# colours (measured on the photographs)
PANEL = (22, 22, 24)
PANEL_HI = (34, 34, 37)
SILK = (236, 236, 232)
SILK_DIM = (170, 170, 168)
RED_ON = (238, 52, 40)
LED_OFF = (58, 30, 30)
KEY_OFF = (52, 52, 55)
WHITE_ON = (250, 246, 236)
FOCUS = (255, 255, 255)
VALUE = (255, 238, 210)

# ------------------------------------------------------------------------------------------------ the panel
# drawing coordinates. kinds: "big" (CUTOFF), "std"; bipolar knobs show a centred overlay
KNOBS = [
    ("LFO1 Rate", 148, 148, "std", False), ("LFO1 Depth", 148, 243, "std", True),
    ("Tune", 448, 148, "std", True), ("OSC2 Freq", 448, 243, "std", True),
    ("Sub Wave", 544, 148, "std", False), ("Mod Amount", 544, 243, "std", True),
    ("OSC1 Wave", 640, 148, "std", False), ("OSC2 Wave", 640, 243, "std", False),
    ("OSC1 Level", 753, 148, "std", False), ("Sub Level", 849, 148, "std", False),
    ("OSC2 Level", 753, 243, "std", False), ("Noise Level", 849, 243, "std", False),
    ("FB/Ext In", 955, 148, "std", False), ("OSC2>Cutoff", 955, 243, "std", False), ("Cutoff", 1075, 188, "big", False),
    ("EG Amount", 1185, 148, "std", True), ("Resonance", 1185, 243, "std", False),
    ("F Env Attack", 1395, 148, "std", False), ("F Env Decay", 1490, 148, "std", False),
    ("F Env Sustain", 1584, 148, "std", False), ("F Env Release", 1679, 148, "std", False),
    ("A Env Attack", 1395, 243, "std", False), ("A Env Decay", 1490, 243, "std", False),
    ("A Env Sustain", 1584, 243, "std", False), ("A Env Release", 1679, 243, "std", False),
    ("Volume", 1795, 195, "std", False), ("Tempo", 148, 445, "std", False),
    ("Glide", 165, 598, "std", False), ("LFO2 Rate", 285, 598, "std", False),
]
KNOB_R = {"big": 52, "std": 28}           # the knob's radius (drawing px)
# keys that toggle an on/off parameter: (parameter, x, y)
TOGGLES = [("LFO1 Sync", 147, 340), ("KB Reset", 241, 340), ("Sync 1>2", 449, 337), ("KB Tracking", 963, 337),
           ("Res Bass", 1185, 337), ("Multi-Trig", 1300, 337), ("F Env Vel", 1395, 337), ("F Env Loop", 1490, 337),
           ("A Env Vel", 1584, 337), ("A Env Loop", 1679, 337), ("Record", 265, 432), ("Play", 330, 432),
           ("Hold", 297, 513), ("LFO2 Pitch", 165, 668), ("LFO2 Cutoff", 231, 668), ("LFO2 Amp", 297, 668)]
# the up/down keys that step a choice (they give it the Q-Link): (parameter, x, y)
STEPPERS = [("LFO1 Wave", 215, 148), ("LFO1 Dest", 215, 243), ("OSC1 Octave", 330, 148), ("OSC2 Octave", 330, 243),
            ("Mod Dest", 520, 337), ("Filter Mode", 1048, 337), ("Direction", 412, 445), ("Page", 494, 445)]
# the lights beside the steppers: (parameter, x, ys top to bottom, the choices they show, labels, label size)
LED_COLUMNS = [
    ("LFO1 Wave", 240, [128, 140, 152, 165], [0, 1, 2, 3], ["~tri", "~saw", "~ramp", "~square"]),
    ("LFO1 Dest", 240, [226, 238, 250, 262], [0, 1, 2, 3], ["CUTOFF", "OSC 2 FREQ", "OSC 1 WAVE", "SUB WAVE"]),
    ("OSC1 Octave", 355, [131, 143, 155, 167], [3, 2, 1, 0], ["4'", "8'", "16'", "32'"]),
    ("OSC2 Octave", 355, [226, 238, 250, 262], [3, 2, 1, 0], ["4'", "8'", "16'", "32'"]),
    ("Mod Dest", 545, [320, 332, 344, 356], [0, 1, 2, 3], ["1 > 2 FM", "F ENV > OSC 2 FREQ", "F ENV > OSC 2 WAVE", "F ENV > SUB WAVE"]),
    ("Filter Mode", 1073, [320, 332, 344, 356], [0, 1, 2, 3], ["4P LOW PASS", "2P LOW PASS", "BAND PASS", "HIGH PASS"]),
]
LS = 12.5            # legends (drawing px)
LEGENDS = [
    (148, 192, "LFO 1 RATE"), (240, 192, "WAVESHAPE"), (148, 287, "LFO 1 DEPTH"), (240, 287, "DESTINATION"),
    (147, 369, "SYNC"), (241, 369, "KB RESET"), (241, 311, "[LFO 1 ASSIGN]"),
    (356, 192, "OCTAVE"), (356, 287, "OCTAVE"), (448, 192, "TUNE"), (448, 287, "OSC 2 FREQ"),
    (544, 192, "SUB WAVE"), (544, 287, "MOD AMOUNT"), (640, 192, "WAVESHAPE"), (640, 287, "WAVESHAPE"),
    (449, 369, "SYNC 1 > 2"), (547, 381, "MOD DESTINATION"),
    (753, 192, "OSC 1"), (849, 192, "SUB OSC"), (753, 287, "OSC 2"), (849, 287, "NOISE"),
    (955, 192, "FB/EXT IN"), (955, 287, "OSC 2 > CUTOFF"), (1075, 262, "CUTOFF"), (1185, 192, "EG AMOUNT"),
    (1185, 287, "RESONANCE"), (963, 369, "KB TRACKING"), (963, 311, "[KB ASSIGN]"), (1075, 381, "MODE"),
    (1185, 369, "RES BASS"),
    (1395, 192, "ATTACK"), (1490, 192, "DECAY"), (1584, 192, "SUSTAIN"), (1679, 192, "RELEASE"),
    (1395, 287, "ATTACK"), (1490, 287, "DECAY"), (1584, 287, "SUSTAIN"), (1679, 287, "RELEASE"),
    (1300, 369, "MULTI-TRIG"), (1395, 369, "F ENV VEL"), (1490, 369, "F ENV LOOP"), (1584, 369, "A ENV VEL"),
    (1679, 369, "A ENV LOOP"), (1490, 311, "[F ENV ASSIGN]"), (1679, 311, "[A ENV ASSIGN]"),
    (1795, 239, "VOLUME"), (1795, 369, "PANEL"), (1795, 311, "[HOLD TO INIT]"),
    (148, 481, "TEMPO"), (148, 493, "[SETTINGS VALUE]"), (297, 405, "SEQ / ARP"), (265, 463, "RECORD"), (265, 476, "[FW/BK]"),
    (330, 463, "PLAY"), (412, 476, "DIRECTION"), (494, 476, "PAGE"), (452, 428, "[ADV]"), (533, 428, "[FLW]"),
    (391, 403, "RND"), (413, 403, "PAT"), (435, 403, "SEQ"), (474, 403, "16"), (488, 403, "32"), (502, 403, "48"), (517, 403, "64"),
    (198, 546, "<  KB OCTAVE  >"), (297, 546, "HOLD"), (297, 496, "[TIE]"),
    (165, 641, "GLIDE"), (285, 641, "LFO 2 RATE"), (165, 700, "PITCH"), (231, 700, "CUTOFF"), (297, 700, "AMP"),
    (231, 712, "DESTINATION"), (175, 960, "PITCH"), (290, 960, "MOD"),
    (1662, 428, "SETTINGS"), (1728, 428, "BANK"), (1795, 428, "PATCH"), (1662, 476, "SAVE"), (1728, 476, "SEQ"),
    (1728, 487, "[PARAM REC]"), (1795, 476, "ARP"),
]
SECTIONS = [(192, 97, "LFO 1"), (497, 97, "OSCILLATORS"), (800, 97, "MIXER"), (1075, 97, "FILTER"), (1490, 97, "ENVELOPES"),
            (1795, 97, "OUTPUT")]
SEPARATORS = [82, 298, 697, 907, 1243, 1738, 1858]
PGM_X = [577, 643, 709, 775, 840, 906, 972, 1038, 1104, 1170, 1235, 1301, 1367, 1433, 1498, 1564]
PGM_LABELS = ["ARP PATTERN", "ARP OCT", "GATE LENGTH", "NOTE PROB", "NOTE POOL", "GATE PROB", "LENGTH", "SWING",
              "CLOCK DIV", "LFO 1 FADE", "KB S+H", "VELOCITY", "AFTERTOUCH", "EXPRESSION", "MIDI CHANNEL", "CONFIG"]
# the knobs' wave pictures at their positions on the scale (0..1)
OSC_WAVES = [(0.03, "fold"), (0.4, "tri"), (0.5, "saw"), (0.6, "square"), (0.97, "pulse")]
SUB_WAVES = [(0.0, "tri"), (0.4, "square"), (1.0, "pulse")]

# ------------------------------------------------------------------------------------------------ JSON helpers
class O(list):
    pass


def obj(*pairs):
    return O(pairs)


def dumps(o):
    if isinstance(o, O):
        return "{" + ", ".join(json.dumps(k) + ": " + dumps(v) for k, v in o) + "}"
    if isinstance(o, (list, tuple)):
        return "[" + ", ".join(dumps(v) for v in o) + "]"
    return json.dumps(o)


def argb(rgb, a=255):
    return "%02x%02x%02x%02x" % (a, rgb[0], rgb[1], rgb[2])


TRANSPARENT = obj(("version", 1), ("focussed", obj(("version", 1), ("colour", "0"), ("image", ""))),
                  ("unfocussed", obj(("version", 1), ("colour", "0"), ("image", ""))))


def bounds(rect, focus="No", invalid="Show", when="Always", cond=None):
    items = [("version", 2 if cond else 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", invalid),
             ("whenVisible", when), ("boundsType", "Absolute"), ("bounds", "%g %g %g %g" % tuple(round(v) for v in rect))]
    if cond:
        items.append(("additionalInvalidatingHandles", [cond]))
    return obj(*items)


def entry(name, typ, data, rect, remap=None, **kw):
    return obj(("version", 2),
               ("componentData", obj(("version", 1), ("name", name), ("type", typ), ("data", data))),
               ("handle remapping", obj(("version", 1), ("map", [obj(("key", k), ("value", v)) for k, v in (remap or [])]))),
               ("bounds", bounds(rect, **kw)))


def action(on, handler, extra=""):
    return obj(("version", 1), ("onAction", on), ("handler", handler), ("handleName", "Data"), ("additionalData", extra))


def component(children, overlay=None, qlink=True):
    acts = [action("Mouse Down", "Q-Link")] if qlink else []
    if overlay:
        acts += [action("Double Click", "Show Overlay", overlay), action("Enter Pressed", "Show Overlay", overlay)]
    return obj(("version", 2), ("actions", acts), ("backgroundData", TRANSPARENT), ("ignoreMousePresses", False),
               ("disableCoarseDataWheel", False), ("componentsData", children))


def text_style(height, colour, just, style="SemiBold", case="Original"):
    return obj(("version", 1), ("font", obj(("version", 1), ("name", "Titillium Web"), ("style", style), ("height", float(height)))),
               ("colour", colour), ("justification", just), ("case", case))


def label(kind, rect, height, colour, just, style="SemiBold"):
    data = O([("version", 1), ("textStyle", text_style(height, colour, just, style)), ("type", kind), ("handleName", "Data")])
    return entry(kind.lower(), "Label", data, rect)


PREV_COND = []


def image(name, file, rect, cond=None):
    if cond:
        PREV_COND.append((file, rect, cond))
    return entry(name, "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", file)), rect, cond=cond)


def focus_ring(w, h):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "14ffffff"), ("outlineColour", argb(FOCUS)),
                                       ("backgroundInset", 2.0), ("outlineThickness", 2.0)),
                 (0, 0, w, h), when="WhenFocussed")


def knob_overlay(polarity):
    focus_lost = [obj(("version", 1), ("onAction", "Focus Lost"), ("handler", "Focus Lost"), ("handleName", "Focus Lost"), ("additionalData", ""))]
    data = O([("version", 2), ("version", 1), ("actions", focus_lost), ("overlayType", "Knob With Header"), ("scaleType", "Linear"),
              ("polarityType", polarity), ("showMinusSign", True), ("handleName", "Data")])
    dark = obj(("version", 1), ("focussed", obj(("version", 1), ("colour", "ff1e1d1e"), ("image", ""))),
               ("unfocussed", obj(("version", 1), ("colour", "ff1e1d1e"), ("image", ""))))
    return obj(("version", 2), ("actions", []), ("backgroundData", dark), ("ignoreMousePresses", True), ("disableCoarseDataWheel", False),
               ("componentsData", [entry("overlay", "KnobOverlay", data, (0, 0, 1280, 800))]))


def film(name, strip, frames, rect):
    return entry(name, "Knob", obj(("version", 2), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", frames),
                                   ("invert", False), ("handleName", "Data")), rect)


def button(name, on, off, k, n, rect):
    return entry(name, "Button", obj(("version", 2), ("onImage", on), ("offImage", off), ("buttonId", k),
                                     ("numButtonsInGroup", n), ("handleName", "Data"), ("gestureBehaviour", "Instant")), rect)


# ------------------------------------------------------------------------------------------------ drawing
def pil():
    global Image, ImageDraw, ImageFont, ImageFilter
    from PIL import Image, ImageDraw, ImageFont, ImageFilter  # noqa: F401


def font_path(kind):
    base = "/usr/share/fonts/truetype/"
    cands = {"bold": [base + "roboto/unhinted/RobotoTTF/Roboto-Bold.ttf", base + "dejavu/DejaVuSans-Bold.ttf"],
             "black": [base + "roboto/unhinted/RobotoTTF/Roboto-Black.ttf", base + "dejavu/DejaVuSans-Bold.ttf"],
             "reg": [base + "roboto/unhinted/RobotoTTF/Roboto-Regular.ttf", base + "dejavu/DejaVuSans.ttf"],
             "medium": [base + "roboto/unhinted/RobotoTTF/Roboto-Medium.ttf", base + "dejavu/DejaVuSans-Bold.ttf"],
             "cbold": [base + "roboto/unhinted/RobotoCondensed-Bold.ttf", base + "dejavu/DejaVuSansCondensed-Bold.ttf"]}[kind]
    for p in cands:
        if os.path.isfile(p):
            return p
    raise SystemExit("make_skin.py: no TrueType font found (install fonts-roboto or fonts-dejavu)")


_fonts = {}


def font(kind, size):
    k = (kind, int(round(size * SS)))
    if k not in _fonts:
        _fonts[k] = ImageFont.truetype(font_path(kind), max(4, k[1]))
    return _fonts[k]


def sc(*v):
    return tuple(int(round(x * SS)) for x in v)


def text(d, cx, cy, t, size, col=SILK, kind="bold", anchor="mm"):
    lines = t.split("\n")
    lh = size * 1.05
    y = cy - lh * (len(lines) - 1) / 2
    for ln in lines:
        d.text(sc(cx, y), ln, font=font(kind, size), fill=col + (255,), anchor=anchor)
        y += lh


def wave(d, kind, cx, cy, s, col=SILK, lw_k=0.12):
    """small wave pictures: tri, saw (falling), ramp (rising), square, pulse, fold; the filter's lp, bp, hp"""
    lw = max(1, int(round(s * lw_k * SS)))
    w, h = s * 0.5, s * 0.36
    x0, x1, y0, y1 = cx - w, cx + w, cy - h, cy + h
    if kind == "tri":
        pts = [(x0, y1), (cx, y0), (x1, y1)]
    elif kind == "saw":
        pts = [(x0, y1), (x0, y0), (x1, y1)]
    elif kind == "ramp":
        pts = [(x0, y1), (x1, y0), (x1, y1)]
    elif kind == "square":
        pts = [(x0, y1), (x0, y0), (cx, y0), (cx, y1), (x1, y1), (x1, y0)]
    elif kind == "pulse":
        pts = [(x0, y1), (x0, y0), (x0 + w * 0.35, y0), (x0 + w * 0.35, y1), (x1, y1), (x1, y0)]
    elif kind == "fold":
        pts = [(x0, y1), (x0 + w * 0.3, y0), (x0 + w * 0.55, cy + h * 0.1), (cx, y0 + h * 0.2), (cx + w * 0.45, cy + h * 0.1),
               (x1 - w * 0.3, y0), (x1, y1)]
    else:
        pts = [(x0, cy), (x1, cy)]
    d.line([sc(*p) for p in pts], fill=col + (255,), width=lw, joint="curve")


def scale_ticks(d, cx, cy, r, bipolar=False, size_k=1.0):
    """the white ticks round a knob: eleven, the ends and the middle longer"""
    lw = max(1, int(round(1.4 * size_k * SS)))
    for k in range(11):
        a = math.radians(-150 + 30 * k)
        long_ = k in (0, 10) or (bipolar and k == 5)
        r0, r1 = r * 1.08, r * (1.3 if long_ else 1.2)
        d.line(sc(cx + r0 * math.sin(a), cy - r0 * math.cos(a), cx + r1 * math.sin(a), cy - r1 * math.cos(a)),
               fill=SILK + (255,), width=lw)


def envoy_logo(d, x, cy, h, col=SILK, inner=PANEL):
    """ENVOY in wide, open letters of its own: thick strokes with a dark line inside each (a double line)"""
    u = h / 10.0
    S = {"E": [[(7, 0), (0, 0), (0, 10), (7, 10)], [(0, 5), (5.6, 5)]],
         "N": [[(0, 10), (0, 0), (7, 10), (7, 0)]],
         "V": [[(0, 0), (3.5, 10), (7, 0)]],
         "O": [[(2, 0), (5, 0), (7, 2), (7, 8), (5, 10), (2, 10), (0, 8), (0, 2), (2, 0)]],
         "Y": [[(0, 0), (3.5, 5), (7, 0)], [(3.5, 5), (3.5, 10)]]}
    xx = x
    for lw, c in ((2.2 * u, col), (0.75 * u, inner)):
        xx = x
        for ch in "ENVOY":
            for st in S[ch]:
                pts = [sc(xx + px * u * 1.25, cy - 5 * u + py * u) for px, py in st]
                d.line(pts, fill=c + (255,), width=max(1, int(lw * SS)), joint="curve")
            xx += (7 * 1.25 + 3.6) * u
    return xx


# ------------------------------------------------------------------------------------------------ strips and pictures
def knob_strip(size, big=False):
    """knob_<size>.png: a black knob, its skirt knurled, a soft top, a white pointer line from the middle out"""
    name = "knob_%d%s.png" % (size, "b" if big else "")
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        return name
    S4 = 4
    N = size * S4
    c, R = N / 2, N * 0.47
    body = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    sh = Image.new("L", (N, N), 0)
    ImageDraw.Draw(sh).ellipse((c - R + N * 0.01, c - R + N * 0.04, c + R + N * 0.01, c + R + N * 0.05), fill=190)
    body.paste((0, 0, 0, 255), (0, 0), sh.filter(ImageFilter.GaussianBlur(N * 0.03)))
    bp = body.load()
    topR = R * (0.7 if big else 0.74)
    ridges = 40 if big else 24
    for y in range(int(c - R) - 1, int(c + R) + 2):
        for x in range(int(c - R) - 1, int(c + R) + 2):
            dx, dy = (x + 0.5 - c), (y + 0.5 - c)
            rr = math.hypot(dx, dy)
            ang = math.atan2(dy, dx)
            edgeR = R * (0.965 + 0.035 * math.cos(ang * ridges))
            if rr > edgeR:
                continue
            a = min(1.0, (edgeR - rr) / 1.5)
            lit = max(0.0, -(dx * 0.55 + dy * 0.83) / max(rr, 1))
            if rr < topR:
                # the top: a dark satin dome, lit from the top left
                t = rr / topR
                v = 30 + 26 * lit * (1 - t * 0.6) + 8 * (1 - t)
                col = (int(v), int(v), int(v + 2))
                if rr > topR - 1.4 * S4:
                    col = (12, 12, 13)
            else:
                # the skirt: ridges catching the light
                rid = 0.5 + 0.5 * math.cos(ang * ridges * 2)
                v = 18 + 22 * lit + 10 * rid
                col = (int(v), int(v), int(v + 2))
            bp[x, y] = col + (int(255 * a),)
    strip = Image.new("RGBA", (size, size * KNOB_FRAMES), (0, 0, 0, 0))
    for f in range(KNOB_FRAMES):
        ang = math.radians(-150.0 + 300.0 * f / (KNOB_FRAMES - 1.0))
        im = body.copy()
        dd = ImageDraw.Draw(im)
        r0, r1 = topR * 0.18, R * 0.97
        dd.line([(c + r0 * math.sin(ang), c - r0 * math.cos(ang)), (c + r1 * math.sin(ang), c - r1 * math.cos(ang))],
                fill=(246, 246, 244, 255), width=max(2, int(N * (0.05 if big else 0.06))))
        strip.paste(im.resize((size, size), Image.LANCZOS), (0, f * size))
    strip.save(path, optimize=True)
    return name


def led_size(r, lit):
    return int(math.ceil(r * 5.6 + 4)) if lit else int(math.ceil(r * 2.4 + 2))


def led_image(name, r, colour, lit):
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        return
    S4 = 4
    size = led_size(r, lit)
    N = size * S4
    im = Image.new("RGBA", (N, N), colour + (0,) if lit else (0, 0, 0, 0))
    c = N / 2
    if lit:
        glow = Image.new("L", (N, N), 0)
        ImageDraw.Draw(glow).ellipse((c - r * S4 * 1.9, c - r * S4 * 1.9, c + r * S4 * 1.9, c + r * S4 * 1.9), fill=150)
        im.putalpha(glow.filter(ImageFilter.GaussianBlur(r * S4 * 0.7)))
        d = ImageDraw.Draw(im)
        d.ellipse((c - r * S4, c - r * S4, c + r * S4, c + r * S4), fill=colour + (255,))
        d.ellipse((c - r * S4 * 0.55, c - r * S4 * 0.6, c + r * S4 * 0.1, c - r * S4 * 0.05), fill=(255, 235, 220, 170))
    else:
        d = ImageDraw.Draw(im)
        d.ellipse((c - r * S4 * 1.15, c - r * S4 * 1.15, c + r * S4 * 1.15, c + r * S4 * 1.15), fill=(10, 10, 10, 255))
        d.ellipse((c - r * S4, c - r * S4, c + r * S4, c + r * S4), fill=colour + (255,))
        d.ellipse((c - r * S4 * 0.55, c - r * S4 * 0.6, c + r * S4 * 0.1, c - r * S4 * 0.05), fill=(255, 255, 255, 40))
    im.resize((size, size), Image.LANCZOS).save(path)


def key_images(w, h, lit_colour=RED_ON, tag="r"):
    """a small rubber key: dark grey; lit, its cap glows (red, or white for the playing step)"""
    on, off = "key_%d_%d_%s_on.png" % (w, h, tag), "key_%d_%d_off.png" % (w, h)
    if os.path.exists(os.path.join(OUT, on)):
        return on, off
    S4 = 4
    for name, lit in ((on, True), (off, False)):
        if not lit and os.path.exists(os.path.join(OUT, off)):
            continue
        im = Image.new("RGBA", (w * S4, h * S4), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.rounded_rectangle((0, S4, w * S4 - 1, h * S4 - 1), radius=int(min(w, h) * 0.28 * S4), fill=(6, 6, 7, 255))
        top = lit_colour if lit else KEY_OFF
        for y in range(0, h * S4 - S4):
            t = y / float(h * S4)
            k = 1.08 - 0.25 * t
            col = tuple(min(255, int(v * k)) for v in top)
            d.line((S4, y, w * S4 - S4 - 1, y), fill=col + (255,))
        mask = Image.new("L", im.size, 0)
        ImageDraw.Draw(mask).rounded_rectangle((S4 // 2, 0, w * S4 - S4 // 2 - 1, h * S4 - S4 - 1), radius=int(min(w, h) * 0.26 * S4), fill=255)
        cap = Image.new("RGBA", im.size, (0, 0, 0, 0))
        cap.paste(im, (0, 0), mask)
        base = Image.new("RGBA", im.size, (0, 0, 0, 0))
        ImageDraw.Draw(base).rounded_rectangle((0, S4, w * S4 - 1, h * S4 - 1), radius=int(min(w, h) * 0.28 * S4), fill=(6, 6, 7, 255))
        base.alpha_composite(cap)
        if lit:
            g = Image.new("RGBA", base.size, lit_colour + (0,))
            ga = Image.new("L", base.size, 0)
            ImageDraw.Draw(ga).ellipse((w * S4 * 0.1, h * S4 * 0.05, w * S4 * 0.9, h * S4 * 0.85), fill=120)
            g.putalpha(ga.filter(ImageFilter.GaussianBlur(w * S4 * 0.12)))
            base.alpha_composite(g)
        base.resize((w, h), Image.LANCZOS).save(os.path.join(OUT, name))
    return on, off


def text_button(name, w, h, t, lit, size):
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        return
    S4 = 4
    im = Image.new("RGBA", (w * S4, h * S4), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    fill, ink, edge = ((228, 54, 42), (255, 246, 240), (255, 120, 100)) if lit else ((46, 46, 49), (210, 210, 206), (90, 90, 94))
    d.rounded_rectangle((S4, S4, w * S4 - S4, h * S4 - S4), radius=6 * S4, fill=fill + (255,), outline=edge + (255,), width=S4 * 2)
    f = ImageFont.truetype(font_path("bold"), int(size * S4))
    d.text((w * S4 / 2, h * S4 / 2), t, font=f, fill=ink + (255,), anchor="mm")
    im.resize((w, h), Image.LANCZOS).save(path)


# ------------------------------------------------------------------------------------------------ a page's controls
class Ctx:
    def __init__(self, index, params, defs):
        self.index, self.params, self.defs = index, params, defs
        self.children, self.prev = [], []

    def bind(self, p):
        return [("Data", "Parameter %d" % self.index[p])]


def place_knob(ctx, d, p, cx, cy, size, bipolar=False, big=False, ticks=True):
    r = size / 2
    if ticks:
        scale_ticks(d, cx, cy, r, bipolar, size / 60.0)
    strip = knob_strip(size, big)
    rect = (cx - r, cy - r, size, size)
    cname = "knob_%d%s_%s" % (size, "b" if big else "", "bi" if bipolar else "uni")
    if cname not in ctx.defs:
        ctx.defs[cname] = component([focus_ring(size, size), film("knob", strip, KNOB_FRAMES, (0, 0, size, size))],
                                    "knob overlay bipolar" if bipolar else "knob overlay")
    ctx.children.append(entry(p, cname, obj(("version", 1), ("handleName", "Data")), rect, remap=ctx.bind(p), focus="Yes"))
    ctx.prev.append(("knob", p, rect, strip, KNOB_FRAMES))


def place_toggle(ctx, p, on, off, rect, k=1, n=1):
    cname = "btn_%s_%s_%d_%d_%d_%d" % (on[:-4], off[:-4], k, n, round(rect[2]), round(rect[3]))
    if cname not in ctx.defs:
        ctx.defs[cname] = component([button("button", on, off, k, n, (0, 0, rect[2], rect[3]))], qlink=False)
    ctx.children.append(entry("%s %d" % (p, k), cname, obj(("version", 1), ("handleName", "Data")), rect, remap=ctx.bind(p)))
    ctx.prev.append(("button", p, rect, on, off, k, n))


def place_focus(ctx, p, rect):
    cname = "focus_%d_%d" % (round(rect[2]), round(rect[3]))
    if cname not in ctx.defs:
        ctx.defs[cname] = component([focus_ring(round(rect[2]), round(rect[3]))], "knob overlay")
    ctx.children.append(entry(p + " focus", cname, obj(("version", 1), ("handleName", "Data")), rect, remap=ctx.bind(p), focus="Yes"))


def place_value(ctx, p, rect, size, colour, just="centred", touch=True):
    w, h = round(rect[2]), round(rect[3])
    cname = "value_%d_%d_%d_%s_%s_%d" % (w, h, size, colour, just.split()[0], 1 if touch else 0)
    if cname not in ctx.defs:
        kids = [focus_ring(w, h)] if touch else []
        ctx.defs[cname] = component(kids + [label("Value", (0, 0, w, h), size, colour, just + " verticallyCentred" if just != "centred" else just, "Bold")],
                                    "knob overlay" if touch else None, qlink=touch)
    ctx.children.append(entry(p + " value", cname, obj(("version", 1), ("handleName", "Data")), rect, remap=ctx.bind(p),
                              focus="Yes" if touch else "No"))
    ctx.prev.append(("value", p, rect, size, colour, just))


def blank(so):
    name = "blank_%d.png" % so
    if not os.path.exists(os.path.join(OUT, name)):
        Image.new("RGBA", (so, so), (0, 0, 0, 0)).save(os.path.join(OUT, name))
    return name


def led_radio(ctx, img, p, x, y, r, k, n, colour=RED_ON):
    """a light that is a choice's (or a knob position's) button: touch it to choose; lit while chosen"""
    on, off = "led_%02x%02x%02x_%d_on.png" % (colour + (r,)), "led_%d_off.png" % r
    led_image(on, r, colour, True)
    led_image(off, r, LED_OFF, False)
    so, sf = led_size(r, True), led_size(r, False)
    dark = Image.open(os.path.join(OUT, off)).resize((sf * SS, sf * SS), Image.LANCZOS)
    img.alpha_composite(dark, sc(x - sf / 2, y - sf / 2))
    place_toggle(ctx, p, on, blank(so), (x - so / 2, y - so / 2, so, so), k, n)


def lamp(ctx, img, p, x, y, r, colour=RED_ON, k=1, n=2):
    """a light shown while a parameter has a value (a two-state light by default)"""
    on, off = "led_%02x%02x%02x_%d_on.png" % (colour + (r,)), "led_%d_off.png" % r
    led_image(on, r, colour, True)
    led_image(off, r, LED_OFF, False)
    so, sf = led_size(r, True), led_size(r, False)
    img.alpha_composite(Image.open(os.path.join(OUT, off)).resize((sf * SS, sf * SS), Image.LANCZOS), sc(x - sf / 2, y - sf / 2))
    ctx.children.append(image("%s lamp %d" % (p, k), on, (x - so / 2, y - so / 2, so, so), cond="IndexedEnabling/%d/%d/Parameter %d" % (k, n, ctx.index[p])))


def paste(img, name, x, y, w, h):
    img.alpha_composite(Image.open(os.path.join(OUT, name)).resize((int(w * SS), int(h * SS)), Image.LANCZOS), sc(x, y))


# ------------------------------------------------------------------------------------------------ F1 PANEL
EX, EY = 1280.0 / 1882.0, 628.0 / 960.0
E = EX


def P(x, y):
    return ((x - 8) * EX, (y - 40) * EY)


def draw_panel(ctx, img):
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, W * SS, H * SS), fill=PANEL + (255,))
    # a faint brushed grain on the metal
    rnd = random.Random(7)
    for k in range(900):
        y = rnd.uniform(0, H)
        x = rnd.uniform(0, W)
        d.line(sc(x, y, x + rnd.uniform(20, 90), y), fill=(PANEL[0] + 5, PANEL[1] + 5, PANEL[2] + 6, 255), width=1)
    # where the other pages are (where the rear panel's names are)
    text(d, *P(950, 60), "F2  OSC · MIX / ENV · LFO      F3  ARP / SEQ      F4  MOD / SETTINGS      F5  EFFECTS", 10.5 * E * 1.4,
         SILK_DIM, kind="medium")
    lw = max(1, int(2.2 * E * SS))
    # the sections: their names, the lines between them
    for (x, y, t) in SECTIONS:
        text(d, *P(x, y), t, 15 * E * 1.15, kind="black")
    for x in SEPARATORS:
        d.line(sc(*P(x, 90), *P(x, 385)), fill=SILK + (255,), width=lw)
    # the lines that join controls on the drawing
    def line(pts, w=1.6):
        d.line([sc(*P(*q)) for q in pts], fill=SILK + (255,), width=max(1, int(w * E * SS)), joint="curve")
    line([(215, 268), (215, 290)])
    line([(183, 243), (195, 243)])
    line([(1185, 287), (1185, 323)])
    line([(544, 293), (544, 316)])
    line([(1610, 417), (1640, 417)])
    line([(292, 418), (292, 410), (265, 410), (265, 420)])
    line([(292, 410), (330, 410), (330, 420)])
    line([(135, 690), (135, 718), (330, 718), (330, 690)])
    line([(231, 718), (231, 840), (290, 840)])
    line([(330, 598), (345, 598), (345, 840), (305, 840)])
    # the keyboard's frame and keys
    kx0, kx1, ky0, ky1 = 380, 1862, 548, 1000
    d.rectangle(sc(*P(kx0 - 4, ky0 - 6), *P(kx1 + 4, ky1 + 6)), fill=(8, 8, 9, 255))
    white_w = (kx1 - kx0) / 19.0
    for k in range(19):
        x0 = kx0 + k * white_w
        a, b = P(x0 + 1.5, ky0)
        c, e = P(x0 + white_w - 1.5, ky1)
        d.rounded_rectangle(sc(a, b, c, e), radius=int(3 * SS), fill=(238, 238, 234, 255))
        d.rectangle(sc(a, e - 8 * E, c, e), fill=(214, 214, 210, 255))
    blacks = [0, 1, 3, 4, 5, 7, 8, 10, 11, 12, 14, 15, 17]       # after which white keys a black one sits
    for k in blacks:
        cx = kx0 + (k + 1) * white_w
        a, b = P(cx - white_w * 0.32, ky0)
        c, e = P(cx + white_w * 0.32, ky0 + 290)
        d.rounded_rectangle(sc(a, b, c, e), radius=int(2 * SS), fill=(14, 14, 15, 255))
        d.rectangle(sc(a + 3 * E, b, c - 3 * E, e - 12 * E), fill=(34, 34, 36, 255))
    # the wheels
    for (wx, wy0, wy1) in ((175, 745, 930), (290, 745, 930)):
        a, b = P(wx - 20, wy0)
        c, e = P(wx + 20, wy1)
        d.rounded_rectangle(sc(a - 3, b - 3, c + 3, e + 3), radius=int(4 * SS), fill=(6, 6, 7, 255))
        # a light grey cylinder seen from above: bright where it faces up, its fine ridges darker
        steps = int((e - b) * SS)
        for k in range(steps):
            t = k / float(steps)
            v = 70 + 150 * math.sin(math.pi * (0.08 + 0.84 * t)) ** 1.5
            if (k // SS) % 3 == 0:
                v *= 0.72
            d.line((int(a * SS), int(b * SS) + k, int(c * SS), int(b * SS) + k), fill=(int(v), int(v), int(v * 0.98), 255))
    # legends, the lights' labels, the knobs' wave pictures
    for (x, y, t) in LEGENDS:
        k = 0.82 if t.startswith("[") else (0.62 if t in ("RND", "PAT", "SEQ", "16", "32", "48", "64") and y == 403 else 1.0)
        text(d, *P(x, y), t, LS * E * k, SILK if not t.startswith("[") else SILK_DIM)
    for (p, x, ys, ks, labels) in LED_COLUMNS:
        for y, t in zip(ys, labels):
            lx, ly = P(x + 12, y)
            if t.startswith("~"):
                wave(d, t[1:], lx + 6 * E, ly, 11 * E)
            else:
                text(d, lx, ly, t, 8.2 * E * 1.15, kind="bold", anchor="lm")
    for (p, x, y, kind, bi) in KNOBS:
        if p in ("OSC1 Wave", "OSC2 Wave", "Sub Wave"):
            r = KNOB_R[kind] * E
            cx, cy = P(x, y)
            for pos, kd in (OSC_WAVES if p != "Sub Wave" else SUB_WAVES):
                a = math.radians(max(-112.0, min(112.0, -150 + 300 * pos)))
                wave(d, kd, cx + r * 1.72 * math.sin(a), cy - r * 1.72 * math.cos(a), 10 * E)
        if bi:
            cx, cy = P(x, y)
            r = KNOB_R[kind] * E
            text(d, cx, cy - r * 1.62, "0", 9 * E * 1.2)
    cx, cy = P(1075, 188)
    text(d, cx - 44 * E * 1.3, cy + 38 * E * 1.3, "20Hz", 9 * E * 1.2)
    text(d, cx + 44 * E * 1.3, cy + 38 * E * 1.3, "20K Hz", 9 * E * 1.2)
    # the programmer's sixteen labels and numbers
    for i, x in enumerate(PGM_X):
        text(d, *P(x, 417), PGM_LABELS[i], 7.6 * E * 1.2, kind="bold")
        text(d, *P(x, 476), str(i + 1), 10 * E * 1.2)
    # the name, where the maker's is; the program, where the logo is
    envoy_logo(d, P(382, 0)[0], P(0, 513)[1], 22 * E)
    a, b = P(905, 494)
    c, e = P(1245, 533)
    d.rounded_rectangle(sc(a, b, c, e), radius=int(4 * SS), fill=(4, 4, 5, 255), outline=(90, 90, 94, 255), width=SS)
    text(d, a + 8, (b + e) / 2, "PROGRAM", 9, SILK_DIM, kind="bold", anchor="lm")
    place_value(ctx, "Program View", (a + 66, b + 3, c - a - 72, e - b - 6), 17, argb(VALUE), "left", touch=False)
    place_focus(ctx, "Program", (a, b, c - a, e - b))
    # the knobs
    for (p, x, y, kind, bi) in KNOBS:
        cx, cy = P(x, y)
        size = int(round(2 * KNOB_R[kind] * E)) // 2 * 2
        place_knob(ctx, d, p, cx, cy, size, bipolar=bi, big=(kind == "big"))
    # the keys
    kw, kh = int(round(50 * E)), int(round(28 * E))
    on, off = key_images(kw, kh)
    for (p, x, y) in TOGGLES:
        cx, cy = P(x, y)
        place_toggle(ctx, p, on, off, (cx - kw / 2, cy - kh / 2, kw, kh))
    # the steppers: an up/down key (it gives its choice the Q-Link; touch twice for the list)
    sw, shh = int(round(26 * E)), int(round(48 * E))
    for (p, x, y) in STEPPERS:
        cx, cy = P(x, y)
        if p in ("Direction", "Page"):
            bw = int(round(44 * E))
            a, b = cx - bw / 2, cy - kh / 2
            d.rounded_rectangle(sc(a, b, a + bw, b + kh), radius=int(3 * SS), fill=(6, 6, 7, 255))
            for k in range(2):
                d.rounded_rectangle(sc(a + 2 + k * bw / 2, b + 2, a + bw / 2 - 2 + k * bw / 2, b + kh - 2), radius=int(2 * SS),
                                    fill=KEY_OFF + (255,))
                tx = a + bw / 4 + k * bw / 2
                d.polygon([sc(tx + (3 if k == 0 else -3), b + kh / 2 - 4), sc(tx + (-3 if k == 0 else 3), b + kh / 2), sc(tx + (3 if k == 0 else -3), b + kh / 2 + 4)],
                          fill=SILK + (255,))
            place_focus(ctx, p, (a, b, bw, kh))
            continue
        a, b = cx - sw / 2, cy - shh / 2
        d.rounded_rectangle(sc(a, b, a + sw, b + shh), radius=int(3 * SS), fill=(6, 6, 7, 255))
        for k in range(2):
            yy = b + 2 + k * shh / 2
            d.rounded_rectangle(sc(a + 2, yy, a + sw - 2, yy + shh / 2 - 4), radius=int(2 * SS), fill=KEY_OFF + (255,))
            tx, ty = cx, yy + shh / 4 - 2
            dirn = -1 if k == 0 else 1
            d.polygon([sc(tx - 4, ty - dirn * 2.5), sc(tx + 4, ty - dirn * 2.5), sc(tx, ty + dirn * 3)], outline=SILK + (255,), width=SS)
        place_focus(ctx, p, (a, b, sw, shh))
    # the inert keys (PANEL, SETTINGS, SAVE, SEQ, ARP); BANK and PATCH choose the program
    for (x, y) in ((1795, 337), (1662, 404), (1662, 452), (1728, 452), (1795, 452), (1728, 404), (1795, 404)):
        cx, cy = P(x, y)
        paste(img, off, cx - kw / 2, cy - kh / 2, kw, kh)
    for (x, y) in ((1728, 404), (1795, 404)):
        cx, cy = P(x, y)
        place_focus(ctx, "Program", (cx - kw / 2, cy - kh / 2, kw, kh))
    # KB OCTAVE: < lit below the middle octave, > above it (touch either for the Q-Link)
    for (x, ks) in ((165, (0, 1)), (231, (3, 4))):
        cx, cy = P(x, 513)
        paste(img, off, cx - kw / 2, cy - kh / 2, kw, kh)
        for k in ks:
            ctx.children.append(image("kb octave %d" % k, on, (cx - kw / 2, cy - kh / 2, kw, kh),
                                      cond="IndexedEnabling/%d/5/Parameter %d" % (k, ctx.index["KB Octave"])))
        place_focus(ctx, "KB Octave", (cx - kw / 2, cy - kh / 2, kw, kh))
    # the sixteen keys: the arpeggiator's rhythm (a dim red), the sequence's playing step (white)
    won, _ = key_images(kw, kh, WHITE_ON, "w")
    don, _ = key_images(kw, kh, (150, 34, 28), "d")
    for i, x in enumerate(PGM_X):
        cx, cy = P(x, 442)
        place_toggle(ctx, "Arp Step %d" % (i + 1), don, off, (cx - kw / 2, cy - kh / 2, kw, kh))
        ctx.children.append(image("step now %d" % (i + 1), won, (cx - kw / 2, cy - kh / 2, kw, kh),
                                  cond="IndexedEnabling/%d/17/Parameter %d" % (i + 1, ctx.index["Step Now"])))
    # the lights
    lr = 3
    for (p, x, ys, ks, _) in LED_COLUMNS:
        for y, k in zip(ys, ks):
            led_radio(ctx, img, p, *P(x, y), lr, k, 4)
    for k, x in enumerate((391, 413, 435)):
        led_radio(ctx, img, "Direction", *P(x, 413), lr, k, 3)
    for k, x in enumerate((474, 488, 502, 517)):
        led_radio(ctx, img, "Page", *P(x, 413), lr, k, 4)
    lamp(ctx, img, "LFO1 Light", *P(186, 148), 3)
    lamp(ctx, img, "LFO2 Light", *P(330, 598), 3)
    lamp(ctx, img, "Beat Light", *P(186, 433), 3)


def panel_banks():
    def rect(x0, y0, x1, y1):
        a, b = P(x0, y0)
        c, e = P(x1, y1)
        return (a, b, c - a, e - b)
    return [(rect(400, 110, 697, 300), ["OSC1 Wave", "Sub Wave", "OSC2 Wave", "OSC2 Freq"]),
            (rect(907, 110, 1243, 300), ["Cutoff", "Resonance", "EG Amount", "FB/Ext In"]),
            (rect(1250, 110, 1738, 205), ["F Env Attack", "F Env Decay", "F Env Sustain", "F Env Release"]),
            (rect(697, 110, 907, 300), ["OSC1 Level", "Sub Level", "OSC2 Level", "Noise Level"])]


# ------------------------------------------------------------------------------------------------ the other pages
def frame(img):
    """a zoomed page: the black panel, its brushed grain, a thin rim"""
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, W * SS, H * SS), fill=PANEL + (255,))
    rnd = random.Random(3)
    for k in range(700):
        y = rnd.uniform(0, H)
        x = rnd.uniform(0, W)
        d.line(sc(x, y, x + rnd.uniform(20, 90), y), fill=(PANEL[0] + 5, PANEL[1] + 5, PANEL[2] + 6, 255), width=1)
    return d


def section(img, d, rect, title=None):
    x0, y0, x1, y1 = rect
    d = ImageDraw.Draw(img)
    d.rounded_rectangle(sc(x0, y0, x1, y1), radius=int(6 * SS), outline=(120, 120, 122, 255), width=SS)
    if title:
        f = font("black", 15)
        w = d.textlength(title, font=f) / SS + 16
        d.rectangle(sc((x0 + x1) / 2 - w / 2, y0 - 9, (x0 + x1) / 2 + w / 2, y0 + 9), fill=PANEL + (255,))
        text(d, (x0 + x1) / 2, y0, title, 15, kind="black")
    return d


ROW_H = 152
COL_X = [280, 470, 660, 850]
SIDE_X = 1100


def row_title(d, y, t):
    text(d, 120, y, t, 19, kind="black")


def knob_cell(ctx, d, p, x, y, title, bipolar=False, size=66):
    text(d, x, y - 52, title, 15)
    place_knob(ctx, d, p, x, y, size, bipolar=bipolar)
    place_value(ctx, p, (x - 80, y + 44, 160, 22), 15, argb(VALUE), touch=False)


def key_cell(ctx, d, p, x, y, title, w=60, h=34):
    text(d, x, y - 52, title, 15)
    on, off = key_images(w, h)
    place_toggle(ctx, p, on, off, (x - w / 2, y - h / 2, w, h))
    place_value(ctx, p, (x - 80, y + 44, 160, 22), 15, argb(VALUE), touch=False)


def value_cell(ctx, d, p, x, y, title, w=176):
    text(d, x, y - 52, title, 15)
    d.rounded_rectangle(sc(x - w / 2, y - 24, x + w / 2, y + 24), radius=int(6 * SS), fill=(4, 4, 5, 255), outline=(120, 120, 122, 255), width=SS)
    place_value(ctx, p, (x - w / 2 + 4, y - 20, w - 8, 40), 20, argb(VALUE))


def choice_cell(ctx, d, p, x, y, title, labels, cols=2, bw=80, bh=32):
    text(d, x, y - 52, title, 15)
    n = len(labels)
    rows = (n + cols - 1) // cols
    gx, gy = 6, 6
    tw = cols * bw + (cols - 1) * gx
    th = rows * bh + (rows - 1) * gy
    for k, t in enumerate(labels):
        r, c = divmod(k, cols)
        on = "tb_%s_%d_%d_%d_on.png" % (p.replace(" ", "").replace("&", "").replace(">", "").replace("/", ""), k, bw, bh)
        off = on.replace("_on.png", "_off.png")
        text_button(on, bw, bh, t, True, 13)
        text_button(off, bw, bh, t, False, 13)
        place_toggle(ctx, p, on, off, (x - tw / 2 + c * (bw + gx), y - th / 2 + 8 + r * (bh + gy), bw, bh), k, n)


def cell(ctx, d, c, x, y):
    kind, p, t = c[0], c[1], c[2]
    if kind == "knob":
        knob_cell(ctx, d, p, x, y, t, bipolar=(len(c) > 3 and c[3] is True))
    elif kind == "key":
        key_cell(ctx, d, p, x, y, t)
    elif kind == "value":
        value_cell(ctx, d, p, x, y, t)
    else:
        choice_cell(ctx, d, p, x, y, t, c[3], cols=c[4] if len(c) > 4 else 2)


ROW_PAGES = {
    "OSC · MIX": [
        ("OSC 1", [("choice", "OSC1 Octave", "OCTAVE", ["32'", "16'", "8'", "4'"]), ("knob", "Tune", "TUNE", True),
                   ("knob", "OSC1 Wave", "WAVESHAPE"), ("knob", "Sub Wave", "SUB WAVE")]),
        ("OSC 2", [("choice", "OSC2 Octave", "OCTAVE", ["32'", "16'", "8'", "4'"]), ("knob", "OSC2 Freq", "OSC 2 FREQ", True),
                   ("knob", "OSC2 Wave", "WAVESHAPE"), ("knob", "Mod Amount", "MOD AMOUNT", True)]),
        ("MIXER", [("knob", "OSC1 Level", "OSC 1"), ("knob", "Sub Level", "SUB OSC"), ("knob", "OSC2 Level", "OSC 2"),
                   ("knob", "Noise Level", "NOISE")]),
        ("FILTER", [("knob", "Cutoff", "CUTOFF"), ("knob", "Resonance", "RESONANCE"), ("knob", "EG Amount", "EG AMOUNT", True),
                    ("knob", "FB/Ext In", "FB/EXT IN")]),
    ],
    "ENV · LFO": [
        ("FILTER ENV", [("knob", "F Env Attack", "ATTACK"), ("knob", "F Env Decay", "DECAY"), ("knob", "F Env Sustain", "SUSTAIN"),
                        ("knob", "F Env Release", "RELEASE")]),
        ("AMP ENV", [("knob", "A Env Attack", "ATTACK"), ("knob", "A Env Decay", "DECAY"), ("knob", "A Env Sustain", "SUSTAIN"),
                     ("knob", "A Env Release", "RELEASE")]),
        ("LFO 1", [("knob", "LFO1 Rate", "RATE"), ("knob", "LFO1 Depth", "DEPTH", True),
                   ("choice", "LFO1 Dest", "DESTINATION", ["CUTOFF", "OSC2 FREQ", "OSC1 WAVE", "SUB WAVE"]), ("knob", "LFO1 Fade", "FADE", True)]),
        ("PERFORM", [("knob", "LFO2 Rate", "LFO 2 RATE"), ("knob", "Glide", "GLIDE"), ("knob", "OSC2>Cutoff", "OSC 2 > CUTOFF"),
                     ("knob", "Volume", "VOLUME")]),
    ],
}


def side(ctx, img, d, name, i, cy):
    """the extra controls at a row's end: the wave positions, the keys and lights of the section"""
    d = ImageDraw.Draw(img)
    x = SIDE_X
    on, off = key_images(52, 30)
    def small_key(p, xx, yy, t):
        text(d, xx, yy - 28, t, 11.5)
        place_toggle(ctx, p, on, off, (xx - 26, yy - 15, 52, 30))
    if name == "OSC · MIX" and i < 2:
        p = "OSC%d Wave" % (i + 1)
        # the wave positions: touch one (fold, triangle, saw, square, narrow pulse)
        for j, (k, kd) in enumerate(((0, "fold"), (4, "tri"), (5, "saw"), (6, "square"), (10, "pulse"))):
            xx = x - 120 + 44 * j
            wave(d, kd, xx, cy - 30, 22)
            led_radio(ctx, img, p, xx, cy - 4, 6, k, 11)
        text(d, x + 110, cy - 4, "touch\na wave", 11, SILK_DIM, kind="reg")
        if i == 0:
            text(d, x - 120, cy + 44, "SUB", 12, SILK_DIM)
            for j, (k, kd) in enumerate(((0, "tri"), (2, "square"), (5, "pulse"))):
                xx = x - 76 + 44 * j
                wave(d, kd, xx, cy + 30, 18)
                led_radio(ctx, img, "Sub Wave", xx, cy + 52, 5, k, 6)
        else:
            small_key("Sync 1>2", x + 130, cy - 20, "SYNC 1 > 2")
            for j, t in enumerate(["1>2 FM", "F ENV>FREQ", "F ENV>WAVE", "F ENV>SUB"]):
                xx = x - 120 + 70 * j
                led_radio(ctx, img, "Mod Dest", xx, cy + 46, 5, j, 4)
                text(d, xx, cy + 62, t, 9.5)
    elif name == "OSC · MIX" and i == 3:
        for j, t in enumerate(["4P LP", "2P LP", "BP", "HP"]):
            xx = x - 120 + 46 * j
            text(d, xx, cy - 34, t, 11)
            led_radio(ctx, img, "Filter Mode", xx, cy - 14, 6, j, 4)
        small_key("KB Tracking", x + 90, cy - 20, "KB TRACK")
        small_key("Res Bass", x + 90, cy + 42, "RES BASS")
        text(d, x - 50, cy + 30, "OSC 2 > CUTOFF and LFO 2:", 10, SILK_DIM, kind="reg")
        text(d, x - 50, cy + 44, "F2 again", 10, SILK_DIM, kind="reg")
    elif name == "OSC · MIX" and i == 2:
        text(d, x, cy, "the mixer is clean at unity;\nFB/EXT IN (FILTER) drives it", 12, SILK_DIM, kind="reg")
    elif name == "ENV · LFO" and i == 0:
        small_key("F Env Vel", x - 90, cy, "F ENV VEL")
        small_key("F Env Loop", x, cy, "F ENV LOOP")
        small_key("Multi-Trig", x + 90, cy, "MULTI-TRIG")
    elif name == "ENV · LFO" and i == 1:
        small_key("A Env Vel", x - 90, cy, "A ENV VEL")
        small_key("A Env Loop", x, cy, "A ENV LOOP")
    elif name == "ENV · LFO" and i == 2:
        for j, kd in enumerate(["tri", "saw", "ramp", "square"]):
            xx = x - 120 + 36 * j
            wave(d, kd, xx, cy - 34, 18)
            led_radio(ctx, img, "LFO1 Wave", xx, cy - 12, 6, j, 4)
        lamp(ctx, img, "LFO1 Light", COL_X[0] + 46, cy - 34, 5)
        small_key("LFO1 Sync", x + 40, cy + 8, "SYNC")
        small_key("KB Reset", x + 120, cy + 8, "KB RESET")
    elif name == "ENV · LFO" and i == 3:
        lamp(ctx, img, "LFO2 Light", COL_X[0] + 46, cy - 34, 5)
        for j, (p, t) in enumerate((("LFO2 Pitch", "PITCH"), ("LFO2 Cutoff", "CUTOFF"), ("LFO2 Amp", "AMP"))):
            small_key(p, x - 100 + 66 * j, cy - 4, t)
        small_key("Hold", x + 120, cy + 38, "HOLD")
        text(d, x - 100, cy + 40, "LFO 2: the mod wheel", 10, SILK_DIM, kind="reg")


def draw_rows(ctx, img, name):
    d = frame(img)
    rows = ROW_PAGES[name]
    for i, (title, cells) in enumerate(rows):
        y0 = 12 + i * ROW_H
        d = section(img, d, (16, y0 + 6, 1264, y0 + ROW_H - 4))
        row_title(d, y0 + ROW_H / 2, title)
        cy = y0 + 80
        for j, c in enumerate(cells):
            cell(ctx, d, c, COL_X[j], cy)
        side(ctx, img, d, name, i, cy)
        d = ImageDraw.Draw(img)
    return d


def row_banks(rows):
    return [((180, 12 + i * ROW_H, 760, ROW_H - 10), [c[1] for c in cells] + [None] * (4 - len(cells))) for i, (_, cells) in enumerate(rows)]


# ------------------------------------------------------------------------------------------------ F3 ARP, SEQ
ARP_ROWS = [
    ("ARP", [("value", "Arp Pattern", "PATTERN"), ("value", "Arp Octave", "OCTAVES"), ("knob", "Gate Length", "GATE LENGTH"),
             ("knob", "Swing", "SWING")]),
    ("CLOCK", [("value", "Clock Div", "CLOCK DIV"), ("knob", "Tempo", "TEMPO"), ("choice", "Clock Source", "CLOCK", ["MPC", "TEMPO"]),
               ("choice", "Arp Rest/Skip", "RHYTHM OFF", ["REST", "SKIP"])]),
]


def draw_arp(ctx, img):
    d = frame(img)
    for i, (title, cells) in enumerate(ARP_ROWS):
        y0 = 12 + i * ROW_H
        d = section(img, d, (16, y0 + 6, 1264, y0 + ROW_H - 4))
        row_title(d, y0 + ROW_H / 2, title)
        cy = y0 + 80
        for j, c in enumerate(cells):
            cell(ctx, d, c, COL_X[j], cy)
        d = ImageDraw.Draw(img)
    # PLAY, the direction, FW/BK, HOLD at the first row's end; the tempo's light at the second's
    x, cy = SIDE_X, 12 + 80
    on, off = key_images(60, 34)
    for (p, xx, t) in (("Play", x - 110, "PLAY"), ("Record", x + 110, "FW/BK"), ("Hold", x + 110, "HOLD")):
        if p == "Hold":
            continue
        text(d, xx, cy - 40, t, 13)
        place_toggle(ctx, p, on, off, (xx - 30, cy - 22, 60, 34))
    text(d, x, cy - 40, "DIRECTION", 13)
    for k, t in enumerate(["RND", "PAT", "SEQ"]):
        bw, bh = 52, 30
        o = "tb_Direction_%d_%d_%d_on.png" % (k, bw, bh)
        f = o.replace("_on.png", "_off.png")
        text_button(o, bw, bh, t, True, 13)
        text_button(f, bw, bh, t, False, 13)
        place_toggle(ctx, "Direction", o, f, (x - 84 + k * 56, cy - 20, bw, bh), k, 3)
    text(d, x, cy + 44, "PLAY: hold a chord;  HOLD latches it (F2 again, PERFORM)", 10.5, SILK_DIM, kind="reg")
    lamp(ctx, img, "Beat Light", COL_X[1] + 46, 12 + ROW_H + 80 - 34, 5)
    text(d, x + 10, 12 + ROW_H + 80, "the MPC's tempo unless\nCLOCK is TEMPO", 11, SILK_DIM, kind="reg")
    # the rhythm: sixteen keys over the last two rows
    y0 = 12 + 2 * ROW_H
    d = section(img, d, (16, y0 + 6, 1264, H - 8))
    row_title(d, y0 + 70, "RHYTHM")
    text(d, 120, y0 + 98, "the steps that play", 11, SILK_DIM, kind="reg")
    on, off = key_images(56, 40)
    for k in range(16):
        r, c = divmod(k, 8)
        xx = 280 + c * 120
        yy = y0 + 78 + r * 120
        text(d, xx, yy - 34, str(k + 1), 14)
        place_toggle(ctx, "Arp Step %d" % (k + 1), on, off, (xx - 28, yy - 20, 56, 40))
    return d


SEQ_X = [250, 450, 650, 850]


def draw_seq(ctx, img):
    d = frame(img)
    d = section(img, d, (16, 14, 980, H - 8))
    won = "led_%02x%02x%02x_%d_on.png" % (WHITE_ON + (6,))
    led_image(won, 6, WHITE_ON, True)
    for r in range(4):
        y = 14 + 76 + r * 148
        text(d, 92, y, "STEPS\n%d-%d" % (4 * r + 1, 4 * r + 4), 14, SILK_DIM)
        for c in range(4):
            k = 4 * r + c
            x = SEQ_X[c]
            text(d, x - 60, y - 44, str(k + 1), 15, anchor="mm")
            d.rounded_rectangle(sc(x - 80, y - 26, x + 80, y + 26), radius=int(6 * SS), fill=(4, 4, 5, 255), outline=(120, 120, 122, 255), width=SS)
            place_value(ctx, "Step %d" % (k + 1), (x - 76, y - 22, 152, 44), 22, argb(VALUE))
            lamp(ctx, img, "Step Now", x + 62, y - 44, 6, WHITE_ON, k + 1, 17)
    d = ImageDraw.Draw(img)
    # the page, the length, recording, the probabilities
    x0 = 1000
    d = section(img, d, (x0, 14, 1264, H - 8))
    x = (x0 + 1264) / 2
    text(d, x, 40, "PAGE", 14)
    for k, t in enumerate(["1-16", "17-32", "33-48", "49-64"]):
        bw, bh = 56, 30
        o = "tb_Page_%d_%d_%d_on.png" % (k, bw, bh)
        f = o.replace("_on.png", "_off.png")
        text_button(o, bw, bh, t, True, 12)
        text_button(f, bw, bh, t, False, 12)
        place_toggle(ctx, "Page", o, f, (x0 + 10 + k * 62, 54, bw, bh), k, 4)
    text(d, x - 60, 112, "LENGTH", 13)
    place_knob(ctx, d, "Seq Length", x - 60, 150, 50)
    place_value(ctx, "Seq Length", (x - 120, 180, 120, 20), 13, argb(VALUE), touch=False)
    on, off = key_images(56, 32)
    text(d, x + 60, 112, "RECORD", 13)
    place_toggle(ctx, "Record", on, off, (x + 32, 134, 56, 32))
    text(d, x - 60, 226, "REST", 13)
    place_toggle(ctx, "Seq Rest", on, off, (x - 88, 240, 56, 32))
    text(d, x + 60, 226, "TIE", 13)
    place_toggle(ctx, "Seq Tie", on, off, (x + 32, 240, 56, 32))
    text(d, x, 292, "RECORD, then play keys;\nREST and TIE take a step", 10.5, SILK_DIM, kind="reg")
    for j, (p, t) in enumerate((("Note Prob", "NOTE PROB"), ("Gate Prob", "GATE PROB"))):
        xx = x - 60 + 120 * j
        text(d, xx, 344, t, 12)
        place_knob(ctx, d, p, xx, 384, 50)
        place_value(ctx, p, (xx - 60, 414, 120, 20), 13, argb(VALUE), touch=False)
    text(d, x - 60, 462, "PLAY", 13)
    place_toggle(ctx, "Play", on, off, (x - 88, 476, 56, 32))
    text(d, x + 60, 462, "SEQ MODE", 13)
    place_value(ctx, "Seq Mode", (x + 10, 476, 100, 32), 14, argb(VALUE))
    text(d, x, 544, "DIRECTION SEQ plays the steps;\nthe key held transposes (C4: as written)", 10.5, SILK_DIM, kind="reg")
    return d


def seq_banks():
    return [((150, 14 + 40 + r * 148, 800, 110), ["Step %d" % (4 * r + c + 1) for c in range(4)]) for r in range(4)]


def arp_banks():
    return row_banks(ARP_ROWS)


# ------------------------------------------------------------------------------------------------ F4 MOD, SETTINGS
SOURCES = [("LFO1", "LFO 1  [LFO 1 ASSIGN]"), ("KB", "KEYBOARD  [KB ASSIGN]"), ("F Env", "FILTER ENV  [F ENV ASSIGN]"),
           ("A Env", "AMP ENV  [A ENV ASSIGN]"), ("KB S+H", "KB S+H (a new random value each key)"), ("Velocity", "VELOCITY"),
           ("Aftertouch", "AFTERTOUCH"), ("Expression", "EXPRESSION (CC 11)")]


def draw_mod(ctx, img):
    d = frame(img)
    for r in range(4):
        y0 = 12 + r * ROW_H
        for c in range(2):
            s, t = SOURCES[2 * r + c]
            x0 = 16 + c * 626
            d = section(img, d, (x0, y0 + 6, x0 + 618, y0 + ROW_H - 4))
            text(d, x0 + 20, y0 + 30, t, 14, kind="black", anchor="lm")
            cy = y0 + 92
            d.rounded_rectangle(sc(x0 + 30, cy - 26, x0 + 330, cy + 26), radius=int(6 * SS), fill=(4, 4, 5, 255), outline=(120, 120, 122, 255), width=SS)
            text(d, x0 + 180, cy - 38, "DESTINATION", 11, SILK_DIM)
            place_value(ctx, "Asg %s Dest" % s, (x0 + 34, cy - 22, 292, 44), 22, argb(VALUE))
            text(d, x0 + 430, cy - 46, "AMOUNT", 12)
            place_knob(ctx, d, "Asg %s Amt" % s, x0 + 430, cy - 2, 56, bipolar=True)
            place_value(ctx, "Asg %s Amt" % s, (x0 + 480, cy - 12, 110, 24), 15, argb(VALUE), "left", touch=False)
            d = ImageDraw.Draw(img)
    return d


def mod_banks():
    return [((16, 12 + r * ROW_H, 1248, ROW_H - 10), ["Asg %s Dest" % SOURCES[2 * r][0], "Asg %s Amt" % SOURCES[2 * r][0],
                                                       "Asg %s Dest" % SOURCES[2 * r + 1][0], "Asg %s Amt" % SOURCES[2 * r + 1][0]])
            for r in range(4)]


SET_LEFT = [("Glide Type", "GLIDE TYPE", ["EXPONENTIAL", "LIN RATE", "LIN TIME"], "How a glide moves."),
            ("Legato Glide", "LEGATO GLIDE", ["OFF", "ON"], "ON: a glide only between held keys."),
            ("Note Priority", "NOTE PRIORITY", ["LAST", "LOW", "HIGH"], "Which held key plays."),
            ("LFO1 Range", "LFO 1 RANGE", ["0.05-12 HZ", "0.5-120", "5-1200"], "Up to audio rates."),
            ("Arp Octave", "", [], "")]
SET_RIGHT = [("F Env Reset", "F ENV RESET", ["OFF", "ON"], "ON: a new attack starts from zero."),
             ("A Env Reset", "A ENV RESET", ["OFF", "ON"], ""),
             ("Seq Mode", "SEQ MODE", ["AT KEY", "AT PLAY"], "AT KEY: while a key is held."),
             ("Clock Source", "SEQ/ARP CLOCK", ["MPC", "TEMPO"], "TEMPO: the TEMPO knob (F3)."),
             ("KB Octave", "KB OCTAVE", ["-2", "-1", "0", "+1", "+2"], "The keys, transposed.")]


def choice_row(ctx, d, p, title, labels, hint, x0, y, width, bh=34):
    text(d, x0, y - 22, title, 14, anchor="lm")
    if hint:
        text(d, x0 + width, y - 22, hint, 11, SILK_DIM, kind="reg", anchor="rm")
    n = len(labels)
    gap = 6
    bw = int((width - gap * (n - 1)) / n)
    for k, t in enumerate(labels):
        on = "tb_%s_%d_%d_%d_on.png" % (p.replace(" ", "").replace("/", ""), k, bw, bh)
        off = on.replace("_on.png", "_off.png")
        text_button(on, bw, bh, t, True, 13 if bw > 80 else 12)
        text_button(off, bw, bh, t, False, 13 if bw > 80 else 12)
        place_toggle(ctx, p, on, off, (x0 + k * (bw + gap), y - 4, bw, bh), k, n)


def draw_settings(ctx, img):
    d = frame(img)
    d = section(img, d, (16, 14, 636, H - 8))
    d = section(img, d, (644, 14, 1264, H - 8))
    for i, (p, t, labels, hint) in enumerate(SET_LEFT[:4]):
        choice_row(ctx, d, p, t, labels, hint, 36, 60 + 78 * i, 580)
    for i, (p, t, labels, hint) in enumerate(SET_RIGHT):
        choice_row(ctx, d, p, t, labels, hint, 664, 60 + 78 * i, 580)
    y = 400
    for (p, t, x) in (("Bend Up", "BEND UP", 80), ("Bend Down", "BEND DOWN", 200)):
        text(d, x, y - 40, t, 13)
        place_knob(ctx, d, p, x, y + 6, 52)
        place_value(ctx, p, (x - 60, y + 38, 120, 22), 14, argb(VALUE), touch=False)
    text(d, 400, y - 6, "semitones of the pitch wheel,\nup and down", 11, SILK_DIM, kind="reg")
    py = 540
    text(d, 36, py - 38, "PROGRAM", 14, anchor="lm")
    d.rounded_rectangle(sc(36, py - 22, 616, py + 28), radius=int(6 * SS), fill=(4, 4, 5, 255), outline=(120, 120, 122, 255), width=SS)
    place_value(ctx, "Program View", (48, py - 18, 560, 42), 24, argb(VALUE), "left", touch=False)
    place_focus(ctx, "Program", (36, py - 22, 580, 50))
    envoy_logo(d, 760, 500, 34)
    text(d, 954, 556, "MONOPHONIC ANALOGUE-STYLE SYNTHESIZER", 10, SILK_DIM, kind="medium")
    return d


def settings_banks():
    return [((30, 40, 604, 300), ["Glide Type", "Legato Glide", "Note Priority", "LFO1 Range"]),
            ((654, 40, 596, 380), ["F Env Reset", "A Env Reset", "Seq Mode", "Clock Source"]),
            ((30, 350, 604, 150), ["Bend Up", "Bend Down", "KB Octave", None]),
            ((30, 500, 604, 100), ["Program", None, None, None])]


# ------------------------------------------------------------------------------------------------ F5 EFFECTS
ROUTINGS = ["1 > 2 > 3 > 4", "1+2 > 3 > 4", "1>2  +  3>4", "1 + 2 + 3 + 4"]


def draw_fx(ctx, img):
    d = frame(img)
    for i in range(4):
        y0 = 12 + i * ROW_H
        n = "FX%d" % (i + 1)
        d = section(img, d, (16, y0 + 6, 1264, y0 + ROW_H - 4))
        row_title(d, y0 + ROW_H / 2, "FX %d" % (i + 1))
        cy = y0 + 80
        value_cell(ctx, d, n + " Type", COL_X[0], cy, "TYPE")
        knob_cell(ctx, d, n + " Mix", COL_X[1], cy, "MIX")
        knob_cell(ctx, d, n + " Param 1", COL_X[2], cy, "PARAM 1")
        knob_cell(ctx, d, n + " Param 2", COL_X[3], cy, "PARAM 2")
        d = ImageDraw.Draw(img)
    text(d, SIDE_X, 12 + 28, "ROUTING", 15)
    bw, bh = 200, 42
    for k, t in enumerate(ROUTINGS):
        on = "tb_FXRouting_%d_%d_%d_on.png" % (k, bw, bh)
        off = on.replace("_on.png", "_off.png")
        text_button(on, bw, bh, t, True, 16)
        text_button(off, bw, bh, t, False, 16)
        place_toggle(ctx, "FX Routing", on, off, (SIDE_X - bw / 2, 12 + k * ROW_H + 80 - bh / 2, bw, bh), k, 4)
    text(d, SIDE_X, 12 + 3 * ROW_H + 124, "the effects come after the voice, in stereo", 11, SILK_DIM, kind="reg")
    return d


def fx_banks():
    return [((180, 12 + i * ROW_H, 760, ROW_H - 10), ["FX%d Type" % (i + 1), "FX%d Mix" % (i + 1), "FX%d Param 1" % (i + 1),
                                                     "FX%d Param 2" % (i + 1)]) for i in range(4)]


# ------------------------------------------------------------------------------------------------ main
def main():
    pil()
    params_path = os.path.join(ROOT, "build", "params.json")
    if not os.path.isfile(params_path):
        raise SystemExit("build/params.json is missing: run the SDK's tools/build.py . --target native first")
    info = json.load(open(params_path))
    params = {p["name"]: p for p in info["params"]}
    index = {n: p["index"] for n, p in params.items()}

    os.makedirs(OUT, exist_ok=True)
    os.makedirs(PREVIEW, exist_ok=True)
    for d_ in (OUT, PREVIEW):
        for f in os.listdir(d_):
            if f.endswith((".png", ".json")):
                os.remove(os.path.join(d_, f))

    defs, tabs, qmaps, previews = {}, [], [], []
    defs["knob overlay"] = knob_overlay("Unipolar")
    defs["knob overlay bipolar"] = knob_overlay("Bipolar")
    pages = [("PANEL", 0, 0, draw_panel, panel_banks())]
    for sub, name in enumerate(ROW_PAGES):
        pages.append((name, 1, sub, (lambda nm: lambda c, i: draw_rows(c, i, nm))(name), row_banks(ROW_PAGES[name])))
    pages += [("ARP", 2, 0, draw_arp, arp_banks()),
              ("SEQ", 2, 1, draw_seq, seq_banks()),
              ("MOD", 3, 0, draw_mod, mod_banks()),
              ("SETTINGS", 3, 1, draw_settings, settings_banks()),
              ("EFFECTS", 4, 0, draw_fx, fx_banks())]
    for (name, fn, sub, draw, banks) in pages:
        for _, names_ in banks:
            for n in names_:
                if n and n not in index:
                    raise SystemExit("make_skin.py: no parameter %r" % n)
        img = Image.new("RGBA", (W * SS, H * SS), PANEL + (255,))
        ctx = Ctx(index, params, defs)
        start = len(PREV_COND)
        try:
            draw(ctx, img)
        except KeyError as e:
            raise SystemExit("make_skin.py: page %s: no parameter %s" % (name, e))
        slug = name.lower().replace(" · ", "_").replace(" ", "").replace("-", "_")
        bg_name = "page_%s.png" % slug
        img.resize((W, H), Image.LANCZOS).convert("RGB").save(os.path.join(OUT, bg_name), optimize=True)
        root = obj(("version", 2), ("actions", []),
                   ("backgroundData", obj(("version", 1), ("focussed", obj(("version", 1), ("colour", argb(PANEL)), ("image", ""))),
                                          ("unfocussed", obj(("version", 1), ("colour", argb(PANEL)), ("image", ""))))),
                   ("ignoreMousePresses", False), ("disableCoarseDataWheel", False),
                   ("componentsData", [image("panel", bg_name, (0, 0, W, H))] + ctx.children))
        tabs.append(obj(("version", 1), ("tabName", name), ("fnKeyIndex", fn), ("fnKeySubIndex", sub),
                        ("componentDefinition", root),
                        ("qlinkBoundsData", ["%d %d %d %d" % tuple(round(v) for v in r) for r, _ in banks])))
        ql = {}
        for b, (_, names_) in enumerate(banks):
            for c, n in enumerate(names_):
                ql[13 + c - 4 * b] = index[n] if n else -1
        qmaps.append(obj(("Tab", fn + 1), ("SubTab", sub + 1), ("Bank Direction", "RowTopDown"),
                         ("Q-Links", O([("Q-Link %d" % q, ql.get(q, -1)) for q in range(1, 17)]))))
        previews.append((bg_name, ctx.prev, PREV_COND[start:]))

    tui = obj(("pageData", obj(
        ("version", 1),
        ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                     ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs.items()]))),
        ("replacementStrings", []),
        ("info", obj(("version", 1), ("type", "CompleteDescription"))),
        ("tabs", tabs))))
    open(os.path.join(OUT, "TUI.json"), "w").write(dumps(tui) + "\n")
    program_qlinks = ["Cutoff", "Resonance", "EG Amount", "FB/Ext In", "OSC1 Wave", "OSC2 Wave", "Sub Wave", "OSC2 Freq",
                      "LFO1 Rate", "LFO1 Depth", "Glide", "Mod Amount", "F Env Decay", "A Env Attack", "A Env Release", "Volume"]
    qfile = obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
                ("Screen Mode Q-Links", obj(("version", 4), ("map", qmaps))),
                ("Program Mode Q-Links", O([("Q-Link %d" % (i + 1), index[n]) for i, n in enumerate(program_qlinks)])))
    open(os.path.join(OUT, "Q-Links.json"), "w").write(dumps(qfile) + "\n")
    make_previews(previews, params)
    n_png = len([f for f in os.listdir(OUT) if f.endswith(".png")])
    big = max(Image.open(os.path.join(OUT, f)).size[1] for f in os.listdir(OUT) if f.endswith(".png"))
    print("skins/: %d pages, %d components, %d images (tallest %d px); previews in preview/" % (len(tabs), len(defs), n_png, big))


def cond_true(cond, params_by_index):
    _, k, n, p = cond.split("/")
    v = params_by_index[int(p.split()[1])]["default"]
    return int(round(v * (int(n) - 1))) == int(k)


def make_previews(previews, params):
    by_index = {p["index"]: p for p in params.values()}
    for n, (bg_name, items, conds) in enumerate(previews):
        img = Image.open(os.path.join(OUT, bg_name)).convert("RGBA")
        d = ImageDraw.Draw(img)
        for it in items:
            kind, p, rect = it[0], it[1], it[2]
            x, y, w, h = [int(round(v)) for v in rect]
            v = params[p]["default"] if p in params else 0
            if kind == "knob":
                s = Image.open(os.path.join(OUT, it[3]))
                f = int(round(v * (it[4] - 1)))
                img.alpha_composite(s.crop((0, f * w, w, f * w + w)), (x, y))
            elif kind == "button":
                on, off, k, nn = it[3], it[4], it[5], it[6]
                lit = (v > 0.5) if nn == 1 else int(round(v * (nn - 1))) == k
                img.alpha_composite(Image.open(os.path.join(OUT, on if lit else off)), (x, y))
            elif kind == "value":
                size, colour, just = it[3], it[4], it[5]
                col = tuple(int(colour[i:i + 2], 16) for i in (2, 4, 6))
                f = ImageFont.truetype(font_path("bold"), int(size * 0.95))
                t = params[p]["display"]
                if just.startswith("left"):
                    d.text((x + 2, y + h / 2), t, font=f, fill=col, anchor="lm")
                else:
                    d.text((x + w / 2, y + h / 2), t, font=f, fill=col, anchor="mm")
        for (file, rect, cond) in conds:
            if cond_true(cond, by_index):
                x, y = int(round(rect[0])), int(round(rect[1]))
                img.alpha_composite(Image.open(os.path.join(OUT, file)), (x, y))
        img.convert("RGB").save(os.path.join(PREVIEW, "%02d_%s" % (n + 1, bg_name[5:])))


if __name__ == "__main__":
    main()
