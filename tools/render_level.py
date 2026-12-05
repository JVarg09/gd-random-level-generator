#!/usr/bin/env python3
"""Draws a Geometry Dash level outside the game, with the game's own sprites.

Inputs (all written by the mod's study tools):
  sprites/   from "Export sprites": base_XX.png, detail_XX.png, sprites.csv
  level.txt  from study mode: one save string per object, plus the level settings (colour channels)
  hitboxes.csv (optional) for --hitboxes

  python render_level.py --sprites study/sprites --level study/Blast_Processing_17 --out out/ [--x0 9000 --x1 12000]

The level is cut into strips (--strip units wide). Each object is tinted with the colour its channels have when the
player reaches the object's x (colour triggers fade over their duration, timed with the speed portals). Move / alpha / toggle triggers are ignored,
so objects are drawn where the level file places them.
"""
import argparse
import bisect
import colorsys
import csv
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

# ------------------------------------------------------------------ sprites

class Stamp:
    __slots__ = ("id", "frame", "page", "x", "y", "w", "h", "ax", "ay", "scale", "has_detail", "detail_z",
                 "base_color", "detail_color", "z_layer", "z_order", "editor_only", "off_x", "off_y", "folder", "live", "flip_x", "flip_y", "black", "detail_black")


class Sprites:
    """Stamps from one or more sprite folders (the "Export sprites" output, then study/live_sprites, which holds
    objects copied from running levels and wins where both have the same id)."""

    def __init__(self, *folders):
        self.stamps = {}
        self.pages = {}
        for folder in folders:
            if not folder or not os.path.exists(os.path.join(folder, "sprites.csv")):
                continue
            with open(os.path.join(folder, "sprites.csv"), newline="") as f:
                for r in csv.DictReader(f):
                    if r.get("status") != "ok":
                        continue
                    s = Stamp()
                    s.folder = folder
                    s.id = int(r["id"]); s.frame = r["frame"]; s.page = int(r["page"])
                    s.x, s.y, s.w, s.h = (int(r[k]) for k in ("x", "y", "w", "h"))
                    s.ax, s.ay, s.scale = float(r["ax"]), float(r["ay"]), float(r["scale"])
                    s.has_detail = r["has_detail"] == "1"; s.detail_z = int(r["detail_z"])
                    s.base_color, s.detail_color = int(r["base_color"]), int(r["detail_color"])
                    s.z_layer, s.z_order = int(r["z_layer"]), int(r["z_order"])
                    s.live = s.frame == "live"
                    prev = self.stamps.get(s.id)
                    s.black, s.detail_black = r.get("object_black") == "1", r.get("detail_black") == "1"
                    if prev is not None and s.live:
                        # copies from a level carry that level's colour choices; the export holds the true defaults
                        s.base_color, s.detail_color = prev.base_color, prev.detail_color
                        s.z_layer, s.z_order = prev.z_layer, prev.z_order
                    s.editor_only = s.frame.startswith("edit_") or bool(prev and prev.editor_only)
                    # some objects are drawn shifted from their level position (e.g. spike strips sit on their base)
                    s.off_x, s.off_y = float(r.get("offset_x") or 0), float(r.get("offset_y") or 0)
                    # stamps copied from a flipped object hold the flipped look; drawing flips them back
                    s.flip_x, s.flip_y = r.get("flip_x") == "1", r.get("flip_y") == "1"
                    self.stamps[s.id] = s
        self.cache = {}

    def page(self, s, layer):
        key = (s.folder, layer, s.page)
        if key not in self.pages:
            self.pages[key] = Image.open(os.path.join(s.folder, f"{layer}_{s.page:02}.png")).convert("RGBA")
        return self.pages[key]

    def has_detail(self, s):
        """The mod adds "<name>_color_001.png" for every object; when that frame does not exist the game hands back
        its magenta / black missing-texture checkerboard, which is not a real detail layer."""
        if not s.has_detail:
            return False
        key = (s.id, "ok")
        if key not in self.cache:
            a = np.asarray(self.crop(s, "detail"))
            opaque = a[..., 3] > 200
            magenta = opaque & (a[..., 0] > 200) & (a[..., 1] < 60) & (a[..., 2] > 200)
            black = opaque & (a[..., :3].max(axis=2) < 40)
            n = max(1, int(opaque.sum()))
            fake = magenta.sum() > 0.2 * n and black.sum() > 0.2 * n
            self.cache[key] = bool(opaque.any()) and not fake
        return self.cache[key]

    def crop(self, s, layer):
        key = (s.id, layer)
        if key not in self.cache:
            self.cache[key] = self.page(s, layer).crop((s.x, s.y, s.x + s.w, s.y + s.h))
        return self.cache[key]

# ------------------------------------------------------------------ level file

def parse_object(line):
    p = line.rstrip("\n").split(",")
    return {p[i]: p[i + 1] for i in range(0, len(p) - 1, 2)}


def read_level(folder):
    meta, objects = {}, []
    with open(os.path.join(folder, "level.txt"), encoding="utf-8", errors="replace") as f:
        in_objects = False
        for line in f:
            if not in_objects:
                k, _, v = line.rstrip("\n").partition("=")
                meta[k] = v
                if k == "objects":
                    in_objects = True
                continue
            if line.strip():
                objects.append(parse_object(line))
    return meta, objects


def fnum(d, k, default=0.0):
    try:
        return float(d.get(k, default))
    except ValueError:
        return default

# ------------------------------------------------------------------ colours

DEFAULTS = {1000: (40, 125, 255), 1001: (0, 102, 255), 1002: (255, 255, 255), 1009: (0, 102, 255),
            1010: (0, 0, 0), 1011: (255, 255, 255), 1005: (76, 124, 175), 1006: (0, 187, 187)}
PLAYER = {1: (125, 255, 0), 2: (0, 255, 255)}
LEGACY_TRIGGERS = {29: 1000, 30: 1001, 104: 1002, 105: 1004, 221: 1, 717: 2, 718: 3, 743: 4, 744: 1003, 900: 1009}


class Channel:
    __slots__ = ("rgb", "opacity", "blend", "copy", "hsv", "player")

    def __init__(self, rgb=(255, 255, 255)):
        self.rgb, self.opacity, self.blend, self.copy, self.hsv, self.player = rgb, 1.0, False, 0, None, 0

    def clone(self):
        c = Channel(self.rgb)
        c.opacity, c.blend, c.copy, c.hsv, c.player = self.opacity, self.blend, self.copy, self.hsv, self.player
        return c


def parse_hsv(s):
    if not s:
        return None
    p = s.split("a")
    try:
        h, sat, val = float(p[0]), float(p[1]), float(p[2])
        sadd = len(p) > 3 and p[3] == "1"
        vadd = len(p) > 4 and p[4] == "1"
    except (ValueError, IndexError):
        return None
    return (h, sat, val, sadd, vadd)


def apply_hsv(rgb, hsv):
    if not hsv:
        return rgb
    h, s, v = colorsys.rgb_to_hsv(*(c / 255 for c in rgb))
    dh, ds, dv, sadd, vadd = hsv
    h = (h + dh / 360) % 1
    s = min(1, max(0, s + ds if sadd else s * ds))
    v = min(1, max(0, v + dv if vadd else v * dv))
    return tuple(round(c * 255) for c in colorsys.hsv_to_rgb(h, s, v))


def initial_channels(settings):
    chans = {}
    if settings.startswith("kS38,"):
        body = settings[5:].split(",", 1)[0]
        for entry in body.split("|"):
            if not entry:
                continue
            p = entry.split("_")
            d = {p[i]: p[i + 1] for i in range(0, len(p) - 1, 2)}
            if "6" not in d:
                continue
            c = Channel((int(fnum(d, "1", 255)), int(fnum(d, "2", 255)), int(fnum(d, "3", 255))))
            c.opacity = fnum(d, "7", 1)
            c.blend = d.get("5") == "1"
            c.player = int(fnum(d, "4", -1))
            c.copy = int(fnum(d, "9", 0))
            c.hsv = parse_hsv(d.get("10"))
            chans[int(d["6"])] = c
    return chans


SPEEDS = {200: 251.16, 201: 311.58, 202: 387.42, 203: 468.0, 1334: 576.0}
START_SPEED = {0: 311.58, 1: 251.16, 2: 387.42, 3: 468.0, 4: 576.0}


class Clock:
    """Level x -> seconds since the start, following speed portals."""

    def __init__(self, settings, objects):
        sp = 311.58
        p = settings.split(",")
        for i in range(0, len(p) - 1):
            if p[i] == "kA4":
                try:
                    sp = START_SPEED.get(int(p[i + 1]), sp)
                except ValueError:
                    pass
        portals = sorted((fnum(o, "2"), SPEEDS[int(fnum(o, "1"))]) for o in objects if int(fnum(o, "1")) in SPEEDS)
        self.xs, self.ts, self.speeds = [0.0], [0.0], [sp]
        for x, v in portals:
            if x <= self.xs[-1]:
                continue
            self.ts.append(self.ts[-1] + (x - self.xs[-1]) / self.speeds[-1])
            self.xs.append(x)
            self.speeds.append(v)

    def t(self, x):
        i = max(0, bisect.bisect_right(self.xs, x) - 1)
        return self.ts[i] + (x - self.xs[i]) / self.speeds[i]


def lerp(a, b, f):
    return tuple(round(x + (y - x) * f) for x, y in zip(a, b))


class ColorTimeline:
    """Channel colours at any x. Colour triggers fire when the player reaches them and fade over their duration."""

    def __init__(self, settings, objects):
        self.clock = Clock(settings, objects)
        self.start = initial_channels(settings)
        per = {}
        for o in objects:
            oid = int(fnum(o, "1"))
            if oid != 899 and oid not in LEGACY_TRIGGERS:
                continue
            target = int(fnum(o, "23", 0)) or (1 if oid == 899 else LEGACY_TRIGGERS[oid])
            if target <= 0:
                continue
            c = Channel((int(fnum(o, "7", 255)), int(fnum(o, "8", 255)), int(fnum(o, "9", 255))))
            c.opacity = fnum(o, "35", 1)
            c.blend = o.get("17") == "1"
            c.player = 1 if o.get("15") == "1" else 2 if o.get("16") == "1" else 0
            c.copy = int(fnum(o, "50", 0))
            c.hsv = parse_hsv(o.get("49"))
            per.setdefault(target, []).append((self.clock.t(fnum(o, "2")), max(0.0, fnum(o, "10", 0.5)), c))
        # per channel: trigger times, and the colour each fade starts from
        self.tl = {}
        for cid, lst in per.items():
            lst.sort(key=lambda t: t[0])
            base = self.start.get(cid) or Channel(DEFAULTS.get(cid, (255, 255, 255)))
            starts, times = [], []
            prev = None
            for t0, dur, c in lst:
                if prev is None:
                    s0 = (base.rgb, base.opacity)
                else:
                    s0 = self._eval(prev, t0)
                starts.append(s0)
                times.append(t0)
                prev = (t0, dur, c, s0)
            self.tl[cid] = (times, [(t0, dur, c, s0) for (t0, dur, c), s0 in zip(lst, starts)])
        self.cache = {}

    @staticmethod
    def _eval(entry, t):
        t0, dur, c, (srgb, sop) = entry
        f = 1.0 if dur <= 0 else min(1.0, max(0.0, (t - t0) / dur))
        return lerp(srgb, c.rgb, f), sop + (c.opacity - sop) * f

    def channel(self, cid, t):
        """(Channel settings in force, rgb, opacity) at time t."""
        base = self.start.get(cid)
        if cid in self.tl:
            times, entries = self.tl[cid]
            i = bisect.bisect_right(times, t) - 1
            if i >= 0:
                rgb, op = self._eval(entries[i], t)
                return entries[i][2], rgb, op
        if base is None:
            return None, DEFAULTS.get(cid, (255, 255, 255)), 1.0
        return base, base.rgb, base.opacity

    def resolve(self, x, cid, depth=0):
        """(rgb, opacity, additive) of channel cid when the player is at x."""
        key = (cid, int(x))
        if depth == 0 and key in self.cache:
            return self.cache[key]
        if cid == 1010:
            r = ((0, 0, 0), 1.0, False)
        elif cid == 1011:
            r = ((255, 255, 255), 1.0, False)
        else:
            t = self.clock.t(x)
            c, rgb, op = self.channel(cid, t)
            blend = bool(c and c.blend)
            if c is None and cid == 1007:
                # LBG ("lighter background") follows the background: saturation -0.2, brightness +0.2 (fits recorded colours)
                # (approximation; recorded colours from study mode replace it where available)
                bg, _, _ = self.resolve(x, 1000, depth + 1)
                h, sat, v = colorsys.rgb_to_hsv(*(q / 255 for q in bg))
                rgb = tuple(round(q * 255) for q in colorsys.hsv_to_rgb(h, max(0.0, sat - 0.2), min(1.0, v + 0.2)))
            if c is None and cid == 1012:
                p = DEFAULTS[1005]
                rgb = tuple(int(v + (255 - v) * 0.5) for v in p)
            if c is not None:
                if c.player in PLAYER:
                    rgb = PLAYER[c.player]
                if c.copy and depth < 8:
                    rgb, _, _ = self.resolve(x, c.copy, depth + 1)
                    rgb = apply_hsv(rgb, c.hsv)
            r = (rgb, op, blend)
        if depth == 0:
            self.cache[key] = r
        return r



class LiveColors:
    """Channel colours recorded while the level was played (colors_*.csv from study mode): exact, including fades,
    pulses and derived channels such as LBG. Falls back to the trigger timeline where nothing was recorded."""

    def __init__(self, folder, timeline):
        import glob
        self.tl = timeline
        self.data = {}
        for path in sorted(glob.glob(os.path.join(folder, "colors_*.csv"))):
            with open(path, newline="") as f:
                for r in csv.DictReader(f):
                    try:
                        cid, x = int(r["channel"]), float(r["x"])
                        self.data.setdefault(cid, []).append((x, (int(r["r"]), int(r["g"]), int(r["b"])), float(r["opacity"])))
                    except (KeyError, ValueError):
                        continue
        for cid in self.data:
            self.data[cid].sort(key=lambda t: t[0])
        # recorded colours only cover the part of the level that was played
        self.max_x = max((v[-1][0] for v in self.data.values()), default=-1.0)
        self.xs = {cid: [t[0] for t in v] for cid, v in self.data.items()}

    def __bool__(self):
        return bool(self.data)

    def resolve(self, x, cid, depth=0):
        rgb, op, blend = self.tl.resolve(x, cid, depth)
        if cid in self.data and x <= self.max_x + 30:
            i = bisect.bisect_right(self.xs[cid], x) - 1
            if i >= 0:
                _, rgb, op = self.data[cid][i]
        return rgb, op, blend

# ------------------------------------------------------------------ drawing

ZLAYER_DEFAULT = 5  # T1


def object_transform(o):
    rot = fnum(o, "6")
    sc = fnum(o, "32", 1) or 1
    sx = fnum(o, "128", 1) * sc
    sy = fnum(o, "129", 1) * sc
    if o.get("4") == "1":
        sx = -sx
    if o.get("5") == "1":
        sy = -sy
    return rot, sx, sy


def render_stamp(img, s, rot, sx, sy, R):
    """Resample a stamp (premultiplied RGBA) into output pixels at R px/unit. Returns (array, ox, oy) where
    (ox, oy) is the object's position inside the returned array (pixels, y down)."""
    P = 4.0 * s.scale  # stamp pixels per unit
    th = math.radians(rot)  # clockwise in GD
    c, sn = math.cos(th), math.sin(th)
    # forward: stamp pixel (u, v_down) -> local units -> scaled -> rotated clockwise -> output pixels (y down)
    def fwd(u, v):
        lx, ly = (u - s.ax) / P, ((s.h - v) - s.ay) / P
        lx, ly = lx * sx, ly * sy
        rx, ry = lx * c + ly * sn, -lx * sn + ly * c
        return rx * R, -ry * R
    pts = [fwd(0, 0), fwd(s.w, 0), fwd(0, s.h), fwd(s.w, s.h)]
    x0 = math.floor(min(p[0] for p in pts)) - 1
    y0 = math.floor(min(p[1] for p in pts)) - 1
    x1 = math.ceil(max(p[0] for p in pts)) + 1
    y1 = math.ceil(max(p[1] for p in pts)) + 1
    W, H = x1 - x0, y1 - y0
    if W <= 0 or H <= 0 or W > 8000 or H > 8000:
        return None
    # inverse: output pixel (X, Y) relative to the object -> stamp pixel
    # d = (X/R, -Y/R) ; l = S^-1 Rot^-1 d ; u = ax + lx*P ; v = h - (ay + ly*P)
    def inv_coeffs():
        # rx = lx' c + ly' sn ; ry = -lx' sn + ly' c  ->  lx' = rx c - ry sn ; ly' = rx sn + ry c
        # rx = (X + x0)/R ; ry = -(Y + y0)/R
        a_rx, c_rx = 1 / R, x0 / R
        a_ry, c_ry = -1 / R, -y0 / R
        # lx' = c*rx - sn*ry
        lx_X, lx_Y, lx_c = c * a_rx, -sn * a_ry, c * c_rx - sn * c_ry
        ly_X, ly_Y, ly_c = sn * a_rx, c * a_ry, sn * c_rx + c * c_ry
        lx_X, lx_Y, lx_c = lx_X / sx, lx_Y / sx, lx_c / sx
        ly_X, ly_Y, ly_c = ly_X / sy, ly_Y / sy, ly_c / sy
        u = (lx_X * P, lx_Y * P, s.ax + lx_c * P)
        v = (-ly_X * P, -ly_Y * P, s.h - s.ay - ly_c * P)
        return (u[0], u[1], u[2], v[0], v[1], v[2])
    out = img.transform((W, H), Image.AFFINE, inv_coeffs(), resample=Image.BILINEAR)
    arr = np.asarray(out, dtype=np.float32) / 255.0
    return arr, -x0, -y0


class Canvas:
    def __init__(self, w, h):
        self.rgb = np.zeros((h, w, 3), np.float32)
        self.w, self.h = w, h

    def fill_rect(self, x0, y0, x1, y1, rgb):
        x0, x1 = max(0, int(x0)), min(self.w, int(x1))
        y0, y1 = max(0, int(y0)), min(self.h, int(y1))
        if x0 < x1 and y0 < y1:
            self.rgb[y0:y1, x0:x1] = np.array(rgb, np.float32) / 255

    def blit(self, arr, px, py, tint, opacity, additive):
        h, w = arr.shape[:2]
        x0, y0 = int(round(px)), int(round(py))
        sx0, sy0 = max(0, -x0), max(0, -y0)
        sx1, sy1 = min(w, self.w - x0), min(h, self.h - y0)
        if sx0 >= sx1 or sy0 >= sy1:
            return
        src = arr[sy0:sy1, sx0:sx1]
        rgb = src[..., :3] * (np.array(tint, np.float32) / 255) * opacity
        a = src[..., 3:4] * opacity
        dst = self.rgb[y0 + sy0:y0 + sy1, x0 + sx0:x0 + sx1]
        if additive:
            np.minimum(dst + rgb, 1, out=dst)
        else:
            dst *= 1 - a
            dst += rgb

    def image(self):
        return Image.fromarray((np.clip(self.rgb, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB")


HITBOX_COLORS = {0: (0, 255, 90), 25: (0, 255, 90), 2: (255, 50, 50), 47: (255, 50, 50)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sprites", required=True)
    ap.add_argument("--live", default=None, help="live_sprites folder (default: next to --sprites)")
    ap.add_argument("--level", required=True, help="level study folder (with level.txt)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--x0", type=float, default=None)
    ap.add_argument("--x1", type=float, default=None)
    ap.add_argument("--strip", type=float, default=1500, help="strip width in units")
    ap.add_argument("--res", type=float, default=2, help="pixels per unit (a block is 30 units)")
    ap.add_argument("--hitboxes", action="store_true", help="outline hitboxes from hitboxes.csv")
    ap.add_argument("--ymax", type=float, default=None)
    a = ap.parse_args()

    live_dir = a.live or os.path.join(os.path.dirname(os.path.abspath(a.sprites)), "live_sprites")
    spr = Sprites(a.sprites, live_dir)
    meta, objects = read_level(a.level)
    colors = ColorTimeline(meta.get("settings", ""), objects)
    live_colors = LiveColors(a.level, colors)
    if live_colors:
        colors = live_colors
    R = a.res

    hitboxes = []
    if a.hitboxes and os.path.exists(os.path.join(a.level, "hitboxes.csv")):
        with open(os.path.join(a.level, "hitboxes.csv"), newline="") as f:
            hitboxes = list(csv.DictReader(f))

    # how the game set each object up when it loaded the level (objects.csv, written by study mode): the colour
    # channels and layers it really uses. Without it, the defaults from the sprite export are used.
    live = {}
    if os.path.exists(os.path.join(a.level, "objects.csv")):
        with open(os.path.join(a.level, "objects.csv"), newline="") as f:
            for r in csv.DictReader(f):
                live[int(r["index"])] = r

    # drawable objects with their draw order
    items, missing = [], set()
    for i, o in enumerate(objects):
        oid = int(fnum(o, "1"))
        s = spr.stamps.get(oid)
        if s is None:
            missing.add(oid)
            continue
        lv = live.get(i)
        if s.editor_only or o.get("135") == "1" or (lv and (lv["hide"] == "1" or lv["invisible"] == "1")):
            continue
        if lv:
            zl = int(lv["z_layer"]) or int(lv["default_z_layer"]) or ZLAYER_DEFAULT
            zo = int(lv["z_order"]) or int(lv["default_z_order"])
            cols = {"base": int(lv["base_id"]) or int(lv["base_default"]),
                    "detail": int(lv["detail_id"]) or int(lv["detail_default"])}
            # "black" objects: with no channel of their own the game draws that layer black
            # (also when the level points them at the plain object colour 1004: they still show black)
            if lv.get("object_black") == "1" and cols["base"] in (0, 1004):
                cols["base"] = 1010
            if lv.get("detail_black") == "1" and cols["detail"] in (0, 1004):
                cols["detail"] = 1010
        else:
            zl = int(fnum(o, "24", 0)) or s.z_layer or ZLAYER_DEFAULT
            zo = int(fnum(o, "25", 0)) or s.z_order
            cols = {"base": int(fnum(o, "21", 0)) or s.base_color or 1004,
                    "detail": int(fnum(o, "22", 0)) or s.detail_color}
            if s.black and cols["base"] in (0, 1004):
                cols["base"] = 1010
            if s.detail_black and cols["detail"] in (0, 1004):
                cols["detail"] = 1010
        if lv and lv.get("draw_x"):
            # the game's object layer puts the ground at y = 90; level files put it at 0
            pos = (float(lv["draw_x"]), float(lv["draw_y"]) - 90.0)
        else:
            pos = (fnum(o, "2"), fnum(o, "3"))
            if s.off_x or s.off_y:
                rot, sx, sy = object_transform(o)
                th = math.radians(rot)
                dx, dy = s.off_x * (1 if sx >= 0 else -1), s.off_y * (1 if sy >= 0 else -1)
                pos = (pos[0] + dx * math.cos(th) + dy * math.sin(th), pos[1] - dx * math.sin(th) + dy * math.cos(th))
        items.append((zl, zo, i, oid, o, s, cols, pos))
    items.sort(key=lambda t: (t[0], t[1], t[2]))
    if missing:
        print("no sprite for ids:", sorted(missing), file=sys.stderr)

    xs = [fnum(o, "2") for o in objects]
    lx0 = a.x0 if a.x0 is not None else 0
    lx1 = a.x1 if a.x1 is not None else max(xs) + 300
    os.makedirs(a.out, exist_ok=True)

    tcache = {}
    x = lx0
    n = 0
    while x < lx1:
        X0, X1 = x, min(lx1, x + a.strip)
        near = [t for t in items if X0 - 300 <= fnum(t[4], "2") <= X1 + 300]
        ytop = a.ymax or max([fnum(t[4], "3") for t in near] + [300]) + 90
        ybot = -90
        W, H = int((X1 - X0) * R), int((ytop - ybot) * R)
        cv = Canvas(W, H)
        to_px = lambda lx, ly: ((lx - X0) * R, (ytop - ly) * R)

        # background and ground, per 30-unit column, in the colours of that x
        for cx in np.arange(X0, X1, 30):
            bg, _, _ = colors.resolve(cx, 1000)
            gr, _, _ = colors.resolve(cx, 1001)
            ln, _, _ = colors.resolve(cx, 1002)
            px0, _ = to_px(cx, 0)
            px1, _ = to_px(cx + 30, 0)
            _, gy = to_px(0, 0)
            cv.fill_rect(px0, 0, px1 + 1, gy, bg)
            cv.fill_rect(px0, gy, px1 + 1, H, gr)
            cv.fill_rect(px0, gy - R, px1 + 1, gy + R, ln)

        for zl, zo, i, oid, o, s, cols, (dx_, dy_) in near:
            ox, oy = fnum(o, "2"), fnum(o, "3")
            rot, sx, sy = object_transform(o)
            if s.flip_x:
                sx = -sx
            if s.flip_y:
                sy = -sy
            layers = [("base", "41", "43")]
            if spr.has_detail(s):
                d = ("detail", "42", "44")
                layers = [d] + layers if s.detail_z < 0 else layers + [d]
            for layer, hsvon, hsvkey in layers:
                key = (oid, layer, rot, sx, sy)
                if key not in tcache:
                    tcache[key] = render_stamp(spr.crop(s, layer), s, rot, sx, sy, R)
                r = tcache[key]
                if r is None:
                    continue
                arr, ax, ay = r
                cid = cols[layer] or 1011
                rgb, op, add = colors.resolve(ox, cid)
                if o.get(hsvon) == "1":
                    rgb = apply_hsv(rgb, parse_hsv(o.get(hsvkey)))
                px, py = to_px(dx_, dy_)
                cv.blit(arr, px - ax, py - ay, rgb, op, add)

        img = cv.image()
        if hitboxes:
            dr = ImageDraw.Draw(img)
            for hb in hitboxes:
                t = int(hb["type"])
                if t == 7:
                    continue
                cx = float(hb["x"])
                if cx < X0 - 100 or cx > X1 + 100:
                    continue
                col = HITBOX_COLORS.get(t, (255, 230, 0))
                rad = float(hb["radius"])
                if rad > 0:
                    px, py = to_px(cx, float(hb["y"]))
                    dr.ellipse((px - rad * R, py - rad * R, px + rad * R, py + rad * R), outline=col)
                else:
                    rx, ry, rw, rh = (float(hb[k]) for k in ("rect_x", "rect_y", "rect_w", "rect_h"))
                    if rw <= 0 or rh <= 0:
                        continue
                    p0, p1 = to_px(rx, ry + rh), to_px(rx + rw, ry)
                    dr.rectangle((p0[0], p0[1], p1[0], p1[1]), outline=col)
        name = os.path.join(a.out, f"x{int(X0):06}.png")
        img.save(name, optimize=True)
        print(name, img.size)
        x = X1
        n += 1


if __name__ == "__main__":
    main()
