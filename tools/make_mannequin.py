"""The character of the Third Person template: a jointed mannequin.

Everything about it is worked out here, the body, the skeleton and the
animations, so it belongs to Eyescire Engine and is under its MIT License.

Run: python tools/make_mannequin.py [out.glb]   (needs numpy and Pillow, takes about half a minute)

Meters, y up, it looks along +z and its left is +x. All bones rest without a
turn, so a turn about x swings a limb: minus is forward, plus is back.
"""

import io
import json
import math
import os
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np

PINK, JOINT = 0, 1

# ----- skeleton: name, parent, where the joint is ------------------------------
BONES = [
    ("Hips", None, (0, 0.96, 0)),
    ("Spine", "Hips", (0, 1.06, -0.005)),
    ("Chest", "Spine", (0, 1.19, -0.01)),
    ("Neck", "Chest", (0, 1.495, -0.02)),
    ("Head", "Neck", (0, 1.565, -0.005)),
]
for side, s in (("Left", 1), ("Right", -1)):
    BONES += [
        (side + "UpperArm", "Chest", (s * 0.204, 1.425, -0.015)),
        (side + "LowerArm", side + "UpperArm", (s * 0.204, 1.135, -0.015)),
        (side + "Hand", side + "LowerArm", (s * 0.204, 0.885, -0.015)),
        (side + "UpperLeg", "Hips", (s * 0.092, 0.925, 0)),
        (side + "LowerLeg", side + "UpperLeg", (s * 0.092, 0.50, 0)),
        (side + "Foot", side + "LowerLeg", (s * 0.092, 0.085, 0)),
        (side + "Toes", side + "Foot", (s * 0.092, 0.025, 0.125)),
    ]
INDEX = {b[0]: i for i, b in enumerate(BONES)}
AT = {b[0]: np.array(b[2], float) for b in BONES}
UP = {b[0]: b[1] for b in BONES}

def smooth(xs, ys, x):
    """A curve through the points that does not swing past them."""
    xs, ys = np.asarray(xs, float), np.asarray(ys, float)
    h, d = np.diff(xs), np.diff(ys) / np.diff(xs)
    m = np.zeros(len(xs))
    m[0], m[-1] = d[0], d[-1]
    for i in range(1, len(xs) - 1):
        if d[i - 1] * d[i] > 0:
            a, b = 2 * h[i] + h[i - 1], h[i] + 2 * h[i - 1]
            m[i] = (a + b) / (a / d[i - 1] + b / d[i])
    i = np.clip(np.searchsorted(xs, x) - 1, 0, len(h) - 1)
    t = (x - xs[i]) / h[i]
    return ((1 + 2 * t) * (1 - t) ** 2 * ys[i] + t * (1 - t) ** 2 * h[i] * m[i]
            + t * t * (3 - 2 * t) * ys[i + 1] + t * t * (t - 1) * h[i] * m[i + 1])


# ----- body -----------------------------------------------------------------------
# Every part is a solid given by a function that is negative inside: a loft of
# ovals, clay added or taken off, then cuts where it meets the next part. Rays
# from the part's middle find its skin, once coarsely for the triangles and once
# finely for the pictures (color, bumps, roughness).
SHEET = 2048
PARTS = []


def soft_max(a, b, k):
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.maximum(a, b) + h * h * k * .25


def clay(at, size, amount):
    """A soft lump (or dent, when negative) of up to `amount` meters."""
    at, size = np.array(at, np.float32), np.array(size, np.float32)
    return lambda f, x, y, z: f - amount * np.exp(-(((x - at[0]) / size[0]) ** 2 + ((y - at[1]) / size[1]) ** 2 + ((z - at[2]) / size[2]) ** 2))


def both(at, size, amount):
    """The same lump left and right."""
    c = clay(at, size, amount)
    return lambda f, x, y, z: c(f, np.abs(x), y, z)


def cut(keep, k):
    """Takes away where keep(x, y, z) is above 0, with an edge rounded by k."""
    return lambda f, x, y, z: soft_max(f, keep(x, y, z), k)


def socket(at, r, k=.003):
    return cut(lambda x, y, z: r - np.sqrt((x - at[0]) ** 2 + (y - at[1]) ** 2 + (z - at[2]) ** 2), k)


def dome(at, size, k=.012, up=1):
    """Rounds an end off like a ball around a joint."""
    m = min(size)
    return cut(lambda x, y, z: (np.sqrt(((x - at[0]) / size[0]) ** 2 + (np.maximum((y - at[1]) * up, 0) / size[1]) ** 2 + ((z - at[2]) / size[2]) ** 2) - 1) * m, k)


def seam(where, wide=.0013, deep=.0016, only=None):
    """A thin line pressed into the surface where where() is 0."""
    def g(x, y, z):
        v = np.exp(-(where(x, y, z) / wide) ** 2)
        return v * deep if only is None else v * deep * only(x, y, z)
    return g


def fade(v, a, b):
    t = np.clip((v - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


class Part:
    def __init__(self, name, bone, rows, axis, mesh, ops=(), seams=(), mat=PINK, square=2.0, origin=(0, 0, 0), frame=None, near=(), fine=1.0, side=False):
        """rows: (along, middle a, middle b, half width, half depth front, half depth back)
        in the part's own frame, whose rows are: width, along, depth."""
        self.name, self.bone, self.axis, self.mesh, self.ops, self.seams = name, bone, axis, mesh, list(ops), list(seams)
        self.mat, self.square, self.near, self.fine, self.side = mat, square, near, fine, side
        self.o = np.array(origin, np.float32)
        self.R = np.eye(3, dtype=np.float32) if frame is None else np.array(frame, np.float32)
        r = np.array(sorted(rows), float)
        self.t = np.linspace(r[0, 0], r[-1, 0], 400)
        self.tab = [smooth(r[:, 0], r[:, k], self.t) for k in range(1, 6)]
        PARTS.append(self)

    def solid(self, p, seams=False):
        q = (p - self.o) @ self.R.T
        cx, cz, w, df, db = (np.interp(q[..., 1], self.t, v).astype(np.float32) for v in self.tab)
        a, b = q[..., 0] - cx, q[..., 2] - cz
        d = np.where(b > 0, df, db)
        n = self.square
        rho = np.sqrt(a * a + b * b) + 1e-6
        r = np.sqrt((a / w) ** 2 + (b / d) ** 2) if n == 2 else ((np.abs(a) / w) ** n + (np.abs(b) / d) ** n) ** (1 / n)
        f = rho - rho / np.maximum(r, 1e-4)
        x, y, z = p[..., 0], p[..., 1], p[..., 2]
        for op in self.ops:
            f = op(f, x, y, z)
        if seams:
            for s in self.seams:
                f = f + s(x, y, z)
        return f

    def rays(self, u, v):
        """u along the profile 0..1 (end, side, end), v around 0..1."""
        a0, a1 = self.axis
        ang = 2 * math.pi * v
        lo, hi = np.clip(u / .25, 0, 1), np.clip((u - .75) / .25, 0, 1)
        along = a0 + (a1 - a0) * np.clip((u - .25) / .5, 0, 1)
        tilt = (lo - 1 + hi) * math.pi / 2
        o = np.stack([np.interp(along, self.t, self.tab[0]), along, np.interp(along, self.t, self.tab[1])], -1)
        d = np.stack([np.cos(ang) * np.cos(tilt), np.sin(tilt), np.sin(ang) * np.cos(tilt)], -1)
        return (o @ self.R + self.o).astype(np.float32), (d @ self.R).astype(np.float32)

    def skin(self, u, v, seams=False):
        o, d = self.rays(u, v)
        lo, hi = np.zeros(u.shape, np.float32), np.full(u.shape, .4, np.float32)
        for _ in range(17):
            m = (lo + hi) / 2
            inside = self.solid(o + d * m[..., None], seams) < 0
            lo, hi = np.where(inside, m, lo), np.where(inside, hi, m)
        return o + d * ((lo + hi) / 2)[..., None]

    def normal(self, p, seams=False, e=.0005):
        n = 0
        for k in ((1, -1, -1), (-1, -1, 1), (-1, 1, -1), (1, 1, 1)):
            k = np.array(k, np.float32)
            n = n + k * self.solid(p + k * e, seams)[..., None]
        return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)

    def spread(self):
        """Puts more rows where the profile is long or bends, for even detail."""
        u = np.linspace(0, 1, 420)
        U, V = np.meshgrid(u, np.linspace(0, 1, 20, endpoint=False), indexing="ij")
        p = self.skin(U, V)
        n = self.normal(p)
        self.long = np.linalg.norm(np.diff(p, axis=0), axis=-1).mean(1)
        turn = np.arccos(np.clip((n[1:] * n[:-1]).sum(-1), -1, 1)).mean(1)
        self.round = np.linalg.norm(np.diff(np.concatenate([p, p[:, :1]], 1), axis=1), axis=-1).sum(1).max()
        w = self.long / self.long.sum() + .9 * turn / max(turn.sum(), 1e-6) + .1 / len(turn)
        self.cdf, self.u = np.concatenate([[0], np.cumsum(w) / w.sum()]), u

    def at(self, s):
        return np.interp(s, self.cdf, self.u)


def ball(name, bone, at, r, side=True, mesh=(12, 20), near=(), seams=(), fine=.6):
    Part(name, bone, [(-r, 0, 0, r, r, r), (r, 0, 0, r, r, r)], (-r * .05, r * .05), mesh, mat=JOINT, origin=at, side=side, near=near, fine=fine, seams=seams,
         ops=[lambda f, x, y, z: np.sqrt((x - at[0]) ** 2 + (y - at[1]) ** 2 + (z - at[2]) ** 2) - r])


def body():
    if PARTS:
        return
    P = Part
    # The lines where chest, belly and hips meet.
    rib = lambda x, z: 1.158 + .034 * np.exp(-(x / .058) ** 2) * fade(z, -.03, .06) - .012 * fade(-z, 0, .08)
    crest = lambda x, z: 1.032 + .034 * np.clip(np.abs(x) / .13, 0, 1.2) ** 2 + .010 * fade(-z, 0, .08)
    hip, HIP = (.094, .922, 0), (.0815, .094, .101)
    arm, ARM = (.202, 1.425, -.015), (.0545, .0585, .0585)

    P("pelvis", "Hips", [(.80, 0, 0, .040, .060, .070), (.86, 0, 0, .080, .078, .098), (.91, 0, 0, .125, .094, .117), (.965, 0, 0, .147, .100, .118),
                         (1.02, 0, 0, .1385, .094, .098), (1.065, 0, 0, .1255, .088, .085), (1.10, 0, 0, .122, .086, .081)], (.915, 1.0), (46, 64), square=2.2, near=("belly", "thigh"),
      ops=[both((.068, .915, -.112), (.05, .055, .05), .013), clay((0, .93, -.125), (.012, .06, .05), -.013), both((.112, 1.02, .062), (.03, .03, .04), .005),
           clay((0, .965, .10), (.07, .05, .05), .005),
           cut(lambda x, y, z: y - crest(x, z), .007), cut(lambda x, y, z: .838 - y, .035)],
      seams=[seam(lambda x, y, z: y - crest(x, z) + .016)])
    P("belly", "Spine", [(1.0, 0, 0, .124, .086, .080), (1.08, 0, 0, .1165, .083, .076), (1.15, 0, -.002, .121, .089, .082), (1.24, 0, -.006, .138, .100, .094)],
      (1.10, 1.125), (30, 64), square=2.2, near=("pelvis", "chest", "core"),
      ops=[clay((0, 1.10, .088), (.0075, .08, .04), -.005), both((.032, 1.135, .086), (.022, .020, .03), .0045), both((.031, 1.085, .084), (.022, .022, .03), .0045),
           both((.095, 1.10, .045), (.03, .05, .04), .003), clay((0, 1.10, -.08), (.012, .1, .04), -.006), both((.034, 1.10, -.078), (.02, .1, .03), .004),
           cut(lambda x, y, z: y - rib(x, z) + .0045, .006), cut(lambda x, y, z: crest(x, z) + .0045 - y, .006)])
    P("core", "Spine", [(.98, 0, 0, .105, .072, .068), (1.10, 0, 0, .103, .071, .065), (1.23, 0, -.004, .118, .082, .078)], (1.06, 1.15), (14, 40), mat=JOINT, fine=.5,
      ops=[cut(lambda x, y, z: y - 1.225, .01), cut(lambda x, y, z: .985 - y, .01)])
    P("chest", "Chest", [(1.12, 0, -.002, .120, .087, .080), (1.20, 0, -.006, .137, .099, .094), (1.28, 0, -.010, .152, .110, .106), (1.36, 0, -.014, .165, .108, .110),
                         (1.42, 0, -.018, .174, .092, .100), (1.462, 0, -.021, .160, .076, .086), (1.495, 0, -.022, .110, .064, .070), (1.54, 0, -.020, .066, .060, .062)],
      (1.24, 1.42), (60, 72), square=2.25, near=("belly", "upperarm", "neck", "core"),
      ops=[both((.066, 1.345, .098), (.052, .040, .045), .0135), both((.07, 1.288, .108), (.06, .012, .04), -.0045), clay((0, 1.345, .105), (.012, .055, .04), -.0085),
           both((.072, 1.437, .062), (.062, .0095, .03), .005), clay((0, 1.462, .045), (.016, .016, .03), -.006), both((.068, 1.475, -.026), (.045, .03, .035), .010),
           both((.074, 1.365, -.118), (.040, .055, .04), .0085), clay((0, 1.33, -.118), (.013, .13, .05), -.011), both((.128, 1.27, -.045), (.03, .06, .05), .008),
           both((.10, 1.225, .075), (.028, .018, .04), .0035), clay((0, 1.215, .10), (.02, .02, .03), -.003),
           cut(lambda x, y, z: rib(x, z) - y, .007), cut(lambda x, y, z: y - 1.510 - .25 * (-z - .02), .008), socket((0, 1.540, -.018), .0610, .005)],
      seams=[seam(lambda x, y, z: y - rib(x, z) - .017), seam(lambda x, y, z: np.sqrt((np.abs(x) - .202) ** 2 + (y - 1.425) ** 2 + (.75 * (z + .015)) ** 2) - .083, only=lambda x, y, z: fade(y, 1.355, 1.375))])
    rings = lambda period, at, deep: lambda x, y, z: deep * (.5 - .5 * np.cos((y - at) * 2 * math.pi / period)) ** 3
    P("neck", "Neck", [(1.44, 0, -.024, .056, .054, .055), (1.53, 0, -.016, .0535, .0525, .054), (1.63, 0, -.006, .0535, .0515, .055)], (1.49, 1.58), (16, 36), mat=JOINT, near=("chest", "head"),
      ops=[cut(lambda x, y, z: y - 1.625, .01), cut(lambda x, y, z: 1.45 - y, .01)], seams=[rings(.0125, 1.50, .0028)])
    P("head", "Head", [(1.53, 0, .036, .030, .034, .036), (1.565, 0, .028, .042, .050, .054), (1.60, 0, .014, .0585, .073, .074), (1.645, 0, .004, .0700, .088, .092), (1.70, 0, -.002, .0765, .095, .102),
                       (1.76, 0, -.004, .0760, .092, .100), (1.83, 0, -.004, .074, .09, .097)], (1.635, 1.72), (62, 64), square=2.12, near=("neck",), fine=1.25,
      ops=[dome((0, 1.70, -.004), (.0785, .1, .1005), .02), both((.031, 1.676, .092), (.024, .016, .03), -.0024), clay((0, 1.6995, .095), (.045, .010, .03), .0012),
           clay((0, 1.657, .098), (.013, .028, .03), .0040), both((.043, 1.645, .070), (.018, .014, .03), .0036), clay((0, 1.583, .080), (.022, .014, .03), .0040),
           both((.052, 1.60, .035), (.02, .018, .04), .003),
           cut(lambda x, y, z: 1.560 + .42 * np.maximum(.050 - z, 0) - y - .10 * np.maximum(-z - .02, 0), .014), socket((0, 1.548, -.014), .0600, .005)],
      seams=[seam(lambda x, y, z: z - .004 - .22 * (y - 1.68)), seam(lambda x, y, z: np.sqrt((y - 1.672) ** 2 + (z + .004) ** 2) - .0245, only=lambda x, y, z: fade(np.abs(x), .03, .05))])

    S = dict(side=True)
    out_x = np.array([[0, 0, 1], [1, 0, 0], [0, 1, 0]])       # a part that runs along x
    along_z = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0]])     # a part that runs along z, its front up
    P("ear", "Head", [(.060, 0, 0, .0185, .0185, .0185), (.085, 0, 0, .0175, .0175, .0175)], (.071, .073), (12, 28), mat=JOINT, origin=(0, 1.672, -.004), frame=out_x, near=("head",), fine=1.2, **S,
      ops=[cut(lambda x, y, z: x - .0785, .005), cut(lambda x, y, z: .062 - x, .003)],
      seams=[seam(lambda x, y, z: np.sqrt((y - 1.672) ** 2 + (z + .004) ** 2) - .0105)])

    # ----- leg
    lx, knee, ank = .092, (.092, .50, .002), (.092, .087, 0)
    P("thigh", "LeftUpperLeg", [(.47, .092, .004, .050, .053, .049), (.535, .092, .004, .0525, .057, .052), (.60, .093, .005, .061, .066, .059), (.70, .095, .005, .0735, .080, .074),
                                (.80, .096, .003, .0800, .088, .087), (.88, .095, 0, .0815, .092, .098), (.96, .094, 0, .082, .096, .101), (1.03, .094, 0, .082, .096, .101)],
      (.60, .90), (44, 46), square=2.1, near=("pelvis", "knee", "shin", "kneecap"), **S,
      ops=[dome(hip, HIP, .012), clay((.136, .70, .035), (.03, .10, .04), .0065), clay((.062, .60, .042), (.022, .042, .03), .0075), clay((.100, .72, .080), (.022, .13, .03), .0045),
           clay((.128, .585, .035), (.02, .035, .03), .004), clay((.070, .70, -.070), (.022, .11, .03), .005), clay((.112, .70, -.070), (.022, .11, .03), .005), clay((.091, .62, -.060), (.010, .07, .03), -.004),
           clay((.155, .87, -.02), (.02, .05, .04), -.004), clay((.105, .885, -.095), (.05, .035, .04), .006),
           cut(lambda x, y, z: .509 + .75 * np.maximum(-z, 0) + .10 * np.maximum(z, 0) - y, .006), socket(knee, .0485)],
      seams=[seam(lambda x, y, z: y - .835 - .28 * (x - .095) + .10 * z), seam(lambda x, y, z: y - .553 - .55 * np.maximum(-z, 0) + .1 * np.maximum(z, 0))])
    ball("knee", "LeftLowerLeg", knee, .0465, near=("thigh", "shin", "kneecap"))
    P("kneecap", "LeftLowerLeg", [(.030, 0, 0, .034, .038, .036), (.070, 0, 0, .031, .036, .034)], (.0505, .0525), (14, 28), origin=(.092, .496, 0), frame=along_z, near=("knee", "shin", "thigh"), fine=1.2, **S,
      ops=[cut(lambda x, y, z: np.sqrt((x - .092) ** 2 + (y - .498) ** 2 + (z - .002) ** 2) - .0585, .006), cut(lambda x, y, z: .040 - z, .004)],
      seams=[seam(lambda x, y, z: np.sqrt(((x - .092) / .92) ** 2 + (y - .497) ** 2) - .0215, .0011, .0012)])
    P("shin", "LeftLowerLeg", [(.08, .092, 0, .0300, .0320, .0330), (.14, .092, 0, .0315, .0335, .0365), (.21, .093, -.001, .0390, .0385, .0500), (.29, .094, -.003, .0500, .0440, .0640),
                               (.36, .094, -.003, .0545, .0475, .0670), (.43, .092, 0, .0510, .0490, .0540), (.52, .092, .003, .0500, .0510, .0480)],
      (.17, .41), (42, 40), square=2.08, near=("knee", "kneecap", "ankle", "foot", "thigh"), **S,
      ops=[clay((.090, .32, .052), (.011, .13, .03), .0045), clay((.066, .335, -.050), (.022, .055, .035), .0085), clay((.119, .350, -.048), (.022, .050, .035), .0070), clay((.093, .30, -.068), (.008, .07, .03), -.005),
           clay((.128, .36, .02), (.02, .08, .03), .003), clay((.092, .16, -.034), (.010, .05, .02), .004),
           cut(lambda x, y, z: y - .491 + .75 * np.maximum(-z, 0) + .60 * np.maximum(z - .01, 0), .006), socket(knee, .0485),
           cut(lambda x, y, z: .108 + .25 * np.maximum(z, 0) - y, .005), socket(ank, .0335)],
      seams=[seam(lambda x, y, z: y - .148 - .2 * np.maximum(z, 0)), seam(lambda x, y, z: y - .432 + .55 * np.maximum(-z, 0) + .35 * np.maximum(z, 0))])
    ball("ankle", "LeftFoot", ank, .0315, near=("shin", "foot"))
    P("foot", "LeftFoot", [(-.082, .092, .034, .018, .020, .034), (-.066, .092, .038, .0275, .032, .038), (-.03, .092, .041, .0345, .047, .041), (.01, .092, .038, .0370, .050, .038), (.05, .093, .031, .0405, .042, .031),
                           (.09, .095, .026, .0460, .029, .026), (.14, .095, .022, .0480, .020, .022)], (-.035, .085), (42, 40), square=2.35, frame=along_z, near=("ankle", "shin", "toes"), **S,
      ops=[clay((.060, .024, .03), (.012, .014, .04), -.006), clay((.090, .066, .045), (.012, .02, .05), .004), cut(lambda x, y, z: .003 - y, .007), cut(lambda x, y, z: -.076 - z, .02),
           cut(lambda x, y, z: .0245 - np.sqrt((y - .025) ** 2 + (np.minimum(z - .128, 0)) ** 2), .004), cut(lambda x, y, z: y - .083 + .35 * np.maximum(z, 0), .005), socket(ank, .0335)],
      seams=[seam(lambda x, y, z: y - .0135, .0012, .0016), seam(lambda x, y, z: z + .045 - .35 * (y - .03), only=lambda x, y, z: fade(y, .012, .016))])
    P("toejoint", "LeftToes", [(.050, 0, 0, .017, .017, .017), (.137, 0, 0, .017, .017, .017)], (.065, .122), (12, 20), mat=JOINT, origin=(0, .023, .126), frame=out_x, fine=.5, near=("foot", "toes"), **S,
      ops=[cut(lambda x, y, z: x - .134, .01), cut(lambda x, y, z: .054 - x, .01)])
    P("toes", "LeftToes", [(.10, .095, .022, .0480, .020, .022), (.15, .094, .020, .0475, .0175, .020), (.18, .091, .018, .0420, .0150, .018), (.215, .088, .016, .030, .011, .016)], (.150, .175), (26, 40), square=2.4, frame=along_z, near=("foot", "toejoint"), **S,
      ops=[cut(lambda x, y, z: .003 - y, .006), cut(lambda x, y, z: z - .204 + 2.4 * (x - .078) ** 2 * 10 * .55, .020), cut(lambda x, y, z: .131 - z, .005), clay((.0775, .036, .185), (.0025, .02, .025), -.003),
           clay((.0945, .036, .180), (.0022, .02, .02), -.0022), clay((.1085, .036, .173), (.0022, .02, .02), -.0022), clay((.1215, .034, .165), (.0022, .02, .02), -.0022)],
      seams=[seam(lambda x, y, z: y - .0125, .0012, .0014)])

    # ----- arm
    ax, elbow, wrist = .204, (.204, 1.135, -.015), (.204, .886, -.015)
    P("upperarm", "LeftUpperArm", [(1.11, .204, -.015, .0360, .0375, .0375), (1.165, .204, -.015, .0365, .0400, .0385), (1.225, .204, -.014, .0425, .0475, .0440), (1.29, .204, -.014, .0455, .0490, .0480),
                                   (1.35, .205, -.015, .0500, .0520, .0530), (1.41, .204, -.015, .0560, .0580, .0580), (1.52, .202, -.015, .0560, .0580, .0580)],
      (1.20, 1.415), (40, 38), square=2.06, near=("chest", "elbow", "forearm", "elbowcap"), **S,
      ops=[dome(arm, ARM, .012), clay((.202, 1.250, .030), (.022, .045, .025), .0062), clay((.212, 1.285, -.060), (.022, .050, .025), .0060), clay((.196, 1.195, -.055), (.016, .03, .02), -.003),
           clay((.250, 1.385, -.012), (.025, .038, .035), .0065), clay((.250, 1.315, -.012), (.02, .022, .03), -.0040), clay((.218, 1.37, .038), (.02, .03, .02), .003),
           cut(lambda x, y, z: 1.143 + .70 * np.maximum(z + .015, 0) + .1 * np.maximum(-z - .015, 0) - y, .005), socket(elbow, .0355)],
      seams=[seam(lambda x, y, z: y - 1.322 - .9 * np.abs(z + .013) + .1 * (x - .204), only=lambda x, y, z: fade(x, .195, .21)), seam(lambda x, y, z: y - 1.180 - .5 * np.maximum(z + .015, 0))])
    ball("elbow", "LeftLowerArm", elbow, .0338, near=("upperarm", "forearm", "elbowcap"))
    P("elbowcap", "LeftLowerArm", [(-.055, 0, 0, .021, .024, .024), (-.020, 0, 0, .023, .026, .026)], (-.0385, -.037), (12, 24), origin=(.204, 1.131, -.015), frame=along_z, near=("elbow", "forearm", "upperarm"), fine=1.2, **S,
      ops=[cut(lambda x, y, z: np.sqrt((x - .204) ** 2 + (y - 1.133) ** 2 + (z + .015) ** 2) - .0425, .005), cut(lambda x, y, z: z + .015 + .029, .004)])
    P("forearm", "LeftLowerArm", [(.88, .204, -.015, .0200, .0265, .0260), (.93, .204, -.015, .0215, .0275, .0265), (.98, .204, -.015, .0275, .0325, .0310), (1.04, .204, -.014, .0365, .0395, .0365),
                                  (1.09, .204, -.014, .0385, .0410, .0385), (1.15, .204, -.015, .0360, .0385, .0375)], (.925, 1.085), (36, 32), square=2.1, near=("elbow", "elbowcap", "wrist", "palm", "upperarm"), **S,
      ops=[clay((.232, 1.075, .005), (.02, .035, .025), .0050), clay((.184, 1.060, .010), (.018, .045, .025), .0045), clay((.206, 1.05, .024), (.006, .05, .015), -.0025), clay((.222, 1.02, -.040), (.012, .06, .015), .002),
           cut(lambda x, y, z: y - 1.127 + .70 * np.maximum(z + .015, 0) + .5 * np.maximum(-z - .025, 0), .005), socket(elbow, .0355), cut(lambda x, y, z: .896 - y, .004), socket(wrist, .0215)],
      seams=[seam(lambda x, y, z: y - .926), seam(lambda x, y, z: y - .938), seam(lambda x, y, z: y - 1.082 + .5 * np.maximum(z + .015, 0) + .3 * np.maximum(-z - .015, 0))])
    ball("wrist", "LeftHand", wrist, .0200, mesh=(10, 16), near=("forearm", "palm"))
    knuckles = [(.0325, .795, .0400, .0262, .0215, .0095), (.0110, .7915, .0440, .0290, .0225, .0097), (-.0105, .7935, .0410, .0270, .0220, .0093), (-.0310, .7985, .0330, .0205, .0195, .0083)]
    P("palm", "LeftHand", [(.775, .2035, -.0135, .0105, .042, .041), (.80, .2035, -.0135, .0125, .0425, .0405), (.83, .204, -.0135, .0150, .0410, .0385), (.86, .204, -.0145, .0165, .0310, .0310), (.89, .204, -.015, .0170, .0230, .0230)],
      (.815, .855), (30, 36), square=2.7, near=("wrist", "forearm", "f"), fine=1.2, **S,
      ops=[clay((.190, .838, .012), (.012, .024, .016), .0065), clay((.189, .832, -.040), (.010, .026, .012), .0045), clay((.189, .825, -.012), (.010, .02, .016), -.0035)]
          + [cut(lambda x, y, z: .7975 - y, .004), cut(lambda x, y, z: y - .8745, .004), socket(wrist, .0215)],
      seams=[seam(lambda x, y, z: y - .823, .0010, .0012, only=lambda x, y, z: fade(x, .203, .207))])

    def finger(tag, at, aim, bends, lengths, r):
        """at: the knuckle. aim: which way it points and which way it folds."""
        down, fold = (np.array(v, float) / np.linalg.norm(v) for v in aim)
        a = 0
        for i, (b, ln) in enumerate(zip(bends, lengths)):
            a += math.radians(b)
            d, g = down * math.cos(a) + fold * math.sin(a), fold * math.cos(a) - down * math.sin(a)
            fr = np.array([np.cross(d, g), d, g])
            k = r * (1 - .09 * i)
            ball(tag + "j%d" % i, "LeftHand", tuple(at), k * .88, mesh=(5, 10), fine=.5)
            tip = i == len(lengths) - 1
            P(tag + "%d" % i, "LeftHand", [(-.002, 0, 0, k * .92, k * .96, k * .92), (ln * .3, 0, 0, k * .97, k * 1.04, k * .92), (ln * .75, 0, 0, k * .90, k * .95, k * .90), (ln + .004, 0, 0, k * (.80 if tip else .93), k * (.72 if tip else .93), k * (.72 if tip else .92))],
              (ln * .36, ln * .62), (12, 12) if tip else (10, 12), origin=at, frame=fr, near=(tag + "j%d" % i, tag + "j%d" % (i + 1), "palm"), fine=1.1, **S,
              ops=[cut(lambda x, y, z, at=np.array(at), d=d, k=k: k * .16 - ((x - at[0]) * d[0] + (y - at[1]) * d[1] + (z - at[2]) * d[2]), k * .4),
                   cut(lambda x, y, z, at=np.array(at), d=d, e=ln - (0 if tip else k * .10): ((x - at[0]) * d[0] + (y - at[1]) * d[1] + (z - at[2]) * d[2]) - e, k * (1.5 if tip else .4))])
            at = at + d * ln

    for i, (z, y, a, b, c, r) in enumerate(knuckles):
        finger("f%d" % i, np.array((.2035, y, z)), ((0, -1, .10 - .075 * i), (-1, 0, 0)), (9 + 2 * i, 17 + 2 * i, 13), (a, b, c), r)
    finger("ft", np.array((.194, .848, .013)), ((-.26, -.80, .54), (-.60, -.45, -.35)), (0, 10, 16), (.042, .032, .026), .0118)


# ----- pictures -------------------------------------------------------------------
SHELL_RGB, JOINT_RGB = np.array((240, 152, 142)) / 255, np.array((86, 54, 56)) / 255


def lay_out():
    """Finds the finest detail at which all parts fit on one sheet."""
    gap = 4

    def fit(scale):
        boxes = []
        for i, p in enumerate(PARTS):
            w, h = max(10, round(p.round * scale * p.fine)), max(10, round(p.long.sum() * 1.15 * scale * p.fine))
            for k in range(2 if p.side else 1):
                boxes.append((h, w, i, k))
        boxes.sort(reverse=True)
        x = y = row = 0
        put = {}
        for h, w, i, k in boxes:
            if w + 2 * gap > SHEET:
                return None
            if x + w + 2 * gap > SHEET:
                x, y, row = 0, y + row, 0
            if y + h + 2 * gap > SHEET:
                return None
            put[i, k] = (x + gap, y + gap, w, h)
            x, row = x + w + 2 * gap, max(row, h + 2 * gap)
        return put
    lo, hi = 100, 4000
    while hi - lo > 5:
        m = (lo + hi) / 2
        lo, hi = (m, hi) if fit(m) else (lo, m)
    return fit(lo), gap, lo


def around_dir(p, u, v):
    """Which way v grows on the skin."""
    a = 2 * math.pi * v
    d = np.stack([-np.sin(a), np.zeros_like(a), np.cos(a)], -1)
    return d @ p.R


def paint(i, box, gap):
    """One part's triangles, and its patch of the three pictures."""
    p, (_, _, w, h) = PARTS[i], box
    rows, cols = p.mesh
    s, v = np.meshgrid(np.linspace(0, 1, rows + 1), np.linspace(0, 1, cols + 1), indexing="ij")
    P = p.skin(p.at(s), v)
    P[:, -1] = P[:, 0]
    P[0], P[-1] = P[0].mean(0), P[-1].mean(0)
    N = p.normal(P)
    N[:, -1] = N[:, 0]
    grid = np.arange(P.shape[0] * P.shape[1]).reshape(P.shape[:2])
    a, b, c, d = grid[:-1, :-1], grid[1:, :-1], grid[1:, 1:], grid[:-1, 1:]
    tri = np.concatenate([np.stack([a, b, c], -1)[:-1].reshape(-1, 3), np.stack([a, c, d], -1)[1:].reshape(-1, 3)])
    q, n = P.reshape(-1, 3), N.reshape(-1, 3)
    face = np.cross(q[tri[:, 1]] - q[tri[:, 0]], q[tri[:, 2]] - q[tri[:, 0]])
    if (face * n[tri].mean(1)).sum() < 0:
        tri = tri[:, ::-1]

    # the fine skin, one point per dot, a little past the edges
    py, px = np.meshgrid((np.arange(-gap, h + gap) + .5) / h, (np.arange(-gap, w + gap) + .5) / w, indexing="ij")
    py = np.clip(py, 0, 1)
    u = p.at(py)
    at = p.skin(u, px, True)
    fine = p.normal(at, True, .00045)
    gy, gx = py * rows, (px % 1) * cols
    r0, c0 = np.minimum(gy.astype(int), rows - 1), np.minimum(gx.astype(int), cols - 1)
    fy, fx = (gy - r0)[..., None], (gx - c0)[..., None]
    n = (N[r0, c0] * (1 - fx) + N[r0, c0 + 1] * fx) * (1 - fy) + (N[r0 + 1, c0] * (1 - fx) + N[r0 + 1, c0 + 1] * fx) * fy
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    T = around_dir(p, u, px)
    T = T - n * (T * n).sum(-1, keepdims=True)
    T /= np.maximum(np.linalg.norm(T, axis=-1, keepdims=True), 1e-9)
    B = np.cross(n, T)
    # up on the picture is toward the first row
    up = P[:-1] - P[1:]
    if (np.cross(N[:-1], around_dir(p, p.at(s), v)[:-1]) * up).sum() < 0:
        B = -B
    bump = np.stack([(fine * T).sum(-1), (fine * B).sum(-1), np.maximum((fine * n).sum(-1), .05)], -1)
    bump /= np.linalg.norm(bump, axis=-1, keepdims=True)

    # how much of the sky the parts next to it and its own folds hide
    others = [o for o in PARTS if o is not p and any(o.name == k or (k == "f" and o.name[0] == "f" and o.name[1:2].isdigit()) for k in p.near)]
    hid, total = 0, 0
    for step, weight in ((.0025, 1.0), (.006, .9), (.013, .7), (.026, .5)):
        e = at + fine * step
        f = p.solid(e, True)
        for o in others:
            m = e if p.side == o.side or p.side else np.concatenate([np.abs(e[..., :1]), e[..., 1:]], -1)
            f = np.minimum(f, o.solid(m))
        hid = hid + weight * np.clip(1 - f / step, 0, 1.6)
        total += weight
    open_ = np.clip(1 - hid / total * 1.05, 0, 1)
    line = 0
    for sm in p.seams:
        line = np.maximum(line, sm(at[..., 0], at[..., 1], at[..., 2]) / .0016)
    line = np.clip(line, 0, 1) if p.seams else np.zeros_like(open_)
    base = (SHELL_RGB if p.mat == PINK else JOINT_RGB)[None, None]
    shade = (.34 + .66 * open_ ** .9)[..., None]
    # creases go to a warmer, deeper color instead of gray
    col = base * shade ** np.array((.85, 1.12, 1.10)) * (1 - (.42 if p.mat == PINK else .25) * line[..., None])
    rough = (.40 if p.mat == PINK else .50) + .22 * (1 - open_) + .15 * line
    return q, N.reshape(-1, 3), np.stack([v, s], -1).reshape(-1, 2), tri, col, bump, rough


def ready():
    body()
    for p in PARTS:
        p.spread()


def build(log=print):
    """Points, normals, picture places, triangles and bones, and the pictures."""
    ready()
    put, gap, scale = lay_out()
    log("sheet: one dot is %.2f mm" % (1000 / scale))
    color = np.ones((SHEET, SHEET, 3), np.float32) * SHELL_RGB.astype(np.float32)
    bumps = np.zeros((SHEET, SHEET, 3), np.float32); bumps[..., 2] = 1
    rough = np.full((SHEET, SHEET), .5, np.float32)
    P, N, U, T, J, base = [], [], [], [], [], 0
    with ProcessPoolExecutor(min(6, os.cpu_count() or 1), initializer=ready) as pool:
        painted = list(pool.map(paint, range(len(PARTS)), [put[i, 0] for i in range(len(PARTS))], [gap] * len(PARTS)))
    for i, p in enumerate(PARTS):
        q, n, uv, tri, col, bump, ro = painted[i]
        for k in range(2 if p.side else 1):
            x, y, w, h = put[i, k]
            spot = np.s_[y - gap:y + h + gap, x - gap:x + w + gap]
            bone, a, b, t, c, m, r = p.bone, q, n, uv, col, bump, ro
            if k:           # the right one is the left one in a mirror
                bone, t, tr = bone.replace("Left", "Right"), np.stack([1 - uv[:, 0], uv[:, 1]], -1), tri[:, ::-1]
                a, b = q * (-1, 1, 1), n * (-1, 1, 1)
                c, m, r = c[:, ::-1], m[:, ::-1] * (-1, 1, 1), r[:, ::-1]
            else:
                tr = tri
            color[spot], bumps[spot], rough[spot] = c, m, r
            P.append(a); N.append(b); T.append(tr + base)
            U.append((t * (w, h) + (x, y)) / SHEET)
            J.append(np.full(len(a), INDEX[bone])); base += len(a)
    return (*map(np.concatenate, (P, N, U, T, J)), color, bumps, rough)


def picture(a, quality):
    from PIL import Image
    f = io.BytesIO()
    Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8)).save(f, "JPEG", quality=quality, subsampling=0)
    return f.getvalue()


# ----- animation ----------------------------------------------------------------
def quat(x=0, y=0, z=0):
    """Degrees: first z, then x, then y."""
    q = np.array([0, 0, 0, 1.0])
    for ax, d in ((1, y), (0, x), (2, z)):
        h = math.radians(d) / 2
        r = np.array([0, 0, 0, math.cos(h)])
        r[ax] = math.sin(h)
        q = mul(q, r)
    return q


def mul(a, b):
    return np.array([a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                     a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]])


def spin(q, v):
    u = q[:3]
    return v + 2 * np.cross(u, np.cross(u, v) + q[3] * v)


def back(q):
    return np.array([-q[0], -q[1], -q[2], q[3]])


THIGH = AT["LeftUpperLeg"][1] - AT["LeftLowerLeg"][1]
SHIN = AT["LeftLowerLeg"][1] - AT["LeftFoot"][1]
HEEL, BALL, ANKLE = -.05, .125, .085      # along the foot, and how high the ankle is


def leg(pose, side, ankle_y, ankle_z, pitch):
    """Bends hip and knee so the ankle is there; pitch: toes down is plus."""
    hip = pose["at"] + spin(pose["Hips"], AT[side + "UpperLeg"] - AT["Hips"])
    dy, dz = hip[1] - ankle_y, ankle_z - hip[2]
    d = min(math.hypot(dy, dz), (THIGH + SHIN) * .9995)
    knee = math.pi - math.acos(np.clip((THIGH ** 2 + SHIN ** 2 - d * d) / (2 * THIGH * SHIN), -1, 1))
    lift = math.acos(np.clip((THIGH ** 2 + d * d - SHIN ** 2) / (2 * THIGH * d), -1, 1))
    up = -math.degrees(math.atan2(dz, dy) + lift)
    pose[side + "UpperLeg"] = mul(back(pose["Hips"]), quat(x=up))
    pose[side + "LowerLeg"] = quat(x=math.degrees(knee))
    pose[side + "Foot"] = quat(x=pitch - up - math.degrees(knee))


def planted(z, pitch):
    """The ankle of a foot on the ground whose sole would be at z."""
    p = math.radians(pitch)
    pivot = BALL if pitch > 0 else HEEL
    y, f = ANKLE, -pivot                  # from the pivot to the ankle
    return y * math.cos(p) - f * math.sin(p), z + pivot + f * math.cos(p) + y * math.sin(p)


def stride(phase, speed, period, ground, strike, push, kick, reach):
    """Ankle height, ankle z, foot pitch, toe bend at a phase of the step."""
    travel = speed * period * ground
    front = travel * .5 + reach

    def stance(t):
        pitch = strike * max(0, 1 - t / .16) if t < .16 else push * max(0, (t - .55) / .45) ** 1.6
        y, z = planted(front - travel * t, pitch)
        return y, z, pitch

    if phase < ground:
        y, z, p = stance(phase / ground)
        return y, z, p, -min(p, 40) if p > 0 else 0
    t = (phase - ground) / (1 - ground)
    y0, z0, p0 = stance(1)
    y1, z1, p1 = stance(0)
    # leave and land at the speed of the ground, so the foot does not jerk
    m = -speed * period * (1 - ground)
    z = ((1 + 2 * t) * (1 - t) ** 2 * z0 + t * (1 - t) ** 2 * m * .55 + t * t * (3 - 2 * t) * z1 + t * t * (t - 1) * m * .55)
    y = y0 + (y1 - y0) * t * t * (3 - 2 * t) + kick * math.sin(math.pi * t ** .8) ** 1.4
    s = t * t * (3 - 2 * t)
    return y, z, p0 + (p1 - p0) * min(1, s * 1.15), -max(0, 1 - t * 4) * min(p0, 40)


def cycle(speed, period, ground, strike, push, kick, reach, drop, bob, lean, twist, arm, elbow, out, bend):
    def at(t):
        a = 2 * math.pi * t
        ph = {"Left": t % 1, "Right": (t + .5) % 1}
        mid = ground / 2                       # a leg is under the body here
        hop = math.cos(2 * 2 * math.pi * (t - mid))
        p = {"at": AT["Hips"] + (0, -drop + bob * hop, 0)}
        sw = math.cos(a)                       # +1: the left foot is in front
        p["Hips"] = quat(x=lean * .35, y=-twist * sw, z=1.6 * math.sin(a))
        p["Spine"] = quat(x=lean * .4, y=twist * 1.0 * sw, z=-1.2 * math.sin(a))
        p["Chest"] = quat(x=lean * .35, y=twist * 1.1 * sw, z=-.6 * math.sin(a))
        p["Neck"] = quat(x=-lean * .45, y=-twist * .6 * sw)
        p["Head"] = quat(x=-lean * .45, y=-twist * .5 * sw)
        for side, s in (("Left", 1), ("Right", -1)):
            y, z, pitch, toe = stride(ph[side], speed, period, ground, strike, push, kick, reach)
            leg(p, side, y, z, pitch)
            p[side + "Toes"] = quat(x=toe)
            w = s * math.cos(a - .15)          # arms go against the legs
            p[side + "UpperArm"] = quat(x=arm * w + arm * .15, z=s * out)
            p[side + "LowerArm"] = quat(x=-(elbow - bend * w), z=-s * out * .5)
            p[side + "Hand"] = quat(x=-4)
        return p
    return at


def idle(t):
    a = 2 * math.pi * t
    b = math.sin(a)
    p = {"at": AT["Hips"] + (.004 * math.sin(a), -.012 - .002 * b, 0)}
    p["Hips"] = quat(y=2)
    p["Spine"] = quat(x=.6 + .5 * b, y=-1)
    p["Chest"] = quat(x=-.4 - 1.3 * b)
    p["Neck"] = quat(x=1.0 + .4 * b)
    p["Head"] = quat(x=-.6 + .5 * b, y=1.5 * math.sin(a + 1))
    for side, s in (("Left", 1), ("Right", -1)):
        leg(p, side, ANKLE, .025 * s, 0)
        p[side + "Toes"] = quat()
        p[side + "UpperArm"] = quat(x=2 - .8 * b, z=s * (7 + .8 * b))
        p[side + "LowerArm"] = quat(x=-13 - 1.2 * b, z=-s * 2)
        p[side + "Hand"] = quat(x=-5)
    return p


def jump(t):
    """Push off, legs up, then ready to land. The game moves the body."""
    k = [0, .16, .5, 1]
    g = lambda *v: float(smooth(k, v, np.array(t)))
    p = {"at": AT["Hips"].copy(), "Hips": quat(x=g(6, 2, 6, 3)), "Spine": quat(x=g(8, -4, 6, 4)), "Chest": quat(x=g(6, -5, 4, 3)),
         "Neck": quat(x=g(-6, 2, -5, 0)), "Head": quat(x=g(-6, 4, -5, 2))}
    for side, s in (("Left", 1), ("Right", -1)):
        l = side == "Left"
        p[side + "UpperLeg"] = quat(x=g(-30, 10, -62, -26) if l else g(-30, 14, -20, -12), z=s * 2)
        p[side + "LowerLeg"] = quat(x=g(56, 8, 80, 34) if l else g(56, 10, 52, 26))
        p[side + "Foot"] = quat(x=g(-24, 36, 26, 4) if l else g(-24, 38, 34, 8))
        p[side + "Toes"] = quat(x=g(0, -18, 0, 0))
        p[side + "UpperArm"] = quat(x=g(30, -22, -20, -6) if l else g(30, -14, 10, 2), z=s * g(8, 12, 22, 26))
        p[side + "LowerArm"] = quat(x=g(-24, -40, -48, -36))
        p[side + "Hand"] = quat(x=-6)
    return p


# speed in m/s: the template walks at 166 and runs at 360 with a body of 180 pixels
WALK = dict(speed=1.66, period=.90, ground=.58, strike=-20, push=44, kick=.075, reach=-.055, drop=.047, bob=.028, lean=4,
            twist=5, arm=24, elbow=20, out=6, bend=9)
RUN = dict(speed=3.60, period=.64, ground=.26, strike=-7, push=48, kick=.25, reach=-.10, drop=.030, bob=-.018, lean=11,
           twist=8, arm=40, elbow=84, out=9, bend=14)
CLIPS = [("idle", 3.2, idle, True), ("walk", WALK["period"], cycle(**WALK), True), ("run", RUN["period"], cycle(**RUN), True), ("jump", .6, jump, False)]


# ----- the file -------------------------------------------------------------------
def main(out):
    P, N, U, T, J, color, bumps, rough = build()
    data, views, accs = bytearray(), [], []

    def view(raw, target=None):
        while len(data) % 4:
            data.append(0)
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(raw), **({"target": target} if target else {})})
        data.extend(raw)
        return len(views) - 1

    def add(arr, kind, ctype, target=None):
        a = np.asarray(arr, {5126: "<f4", 5125: "<u4", 5123: "<u2", 5121: "<u1"}[ctype])
        acc = {"bufferView": view(a.tobytes(), target), "componentType": ctype, "count": len(a), "type": kind}
        if kind in ("VEC3", "SCALAR") and ctype == 5126:
            f = a.reshape(len(a), -1)
            acc["min"], acc["max"] = [float(x) for x in f.min(0)], [float(x) for x in f.max(0)]
        accs.append(acc)
        return len(accs) - 1

    count = len(T)
    none = np.zeros((len(P), 3), int)
    prims = [{"attributes": {"POSITION": add(P, "VEC3", 5126, 34962), "NORMAL": add(N, "VEC3", 5126, 34962), "TEXCOORD_0": add(U, "VEC2", 5126, 34962),
                             "JOINTS_0": add(np.column_stack([J, none]), "VEC4", 5121, 34962), "WEIGHTS_0": add(np.column_stack([none[:, 0] + 1, none]), "VEC4", 5126, 34962)},
              "indices": add(T.reshape(-1), "SCALAR", 5125, 34963), "material": 0}]
    metal = np.zeros_like(rough)
    images = [picture(color, 93), picture(bumps * .5 + .5, 95), picture(np.stack([metal, rough, metal], -1)[::2, ::2], 90)]
    pics = [{"bufferView": view(i), "mimeType": "image/jpeg"} for i in images]

    nodes = []
    for n, up, at in BONES:
        rel = AT[n] - (AT[up] if up else 0)
        nodes.append({"name": n, "translation": [float(x) for x in rel]})
        kids = [INDEX[b[0]] for b in BONES if b[1] == n]
        if kids:
            nodes[-1]["children"] = kids
    nodes.append({"name": "Mannequin", "mesh": 0, "skin": 0})
    bind = np.tile(np.eye(4), (len(BONES), 1, 1))
    for i, b in enumerate(BONES):
        bind[i, 3, :3] = -AT[b[0]]            # rows, as the file wants columns
    skin = {"joints": list(range(len(BONES))), "skeleton": 0, "inverseBindMatrices": add(bind.reshape(-1, 16), "MAT4", 5126)}

    anims = []
    for name, length, at, loops in CLIPS:
        n = max(2, round(length * 30)) + 1
        times = np.linspace(0, length, n)
        poses = [at(k / (n - 1) % 1 if loops else k / (n - 1)) for k in range(n)]
        a = {"name": name, "channels": [], "samplers": []}
        tm = add(times, "SCALAR", 5126)
        for b in INDEX:
            q = [poses[0][b]]
            for p in poses[1:]:
                q.append(p[b] if np.dot(p[b], q[-1]) >= 0 else -p[b])
            a["samplers"].append({"input": tm, "output": add(q, "VEC4", 5126), "interpolation": "LINEAR"})
            a["channels"].append({"sampler": len(a["samplers"]) - 1, "target": {"node": INDEX[b], "path": "rotation"}})
        a["samplers"].append({"input": tm, "output": add([p["at"] for p in poses], "VEC3", 5126), "interpolation": "LINEAR"})
        a["channels"].append({"sampler": len(a["samplers"]) - 1, "target": {"node": 0, "path": "translation"}})
        anims.append(a)

    doc = {"asset": {"version": "2.0", "generator": "Eyescire Engine tools/make_mannequin.py", "copyright": "Eyescire Engine contributors, MIT License"},
           "scene": 0, "scenes": [{"nodes": [0, len(BONES)]}], "nodes": nodes, "skins": [skin], "animations": anims,
           "meshes": [{"name": "Mannequin", "primitives": prims}],
           "materials": [{"name": "Mannequin", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 2}},
                          "normalTexture": {"index": 1}}],
           "images": pics, "textures": [{"source": i, "sampler": 0} for i in range(3)], "samplers": [{"wrapS": 33071, "wrapT": 33071}],
           "accessors": accs, "bufferViews": views, "buffers": [{"byteLength": 0}]}
    while len(data) % 4:
        data.append(0)
    doc["buffers"][0]["byteLength"] = len(data)
    s = json.dumps(doc, separators=(",", ":")).encode()
    s += b" " * (-len(s) % 4)
    with open(out, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 28 + len(s) + len(data)) + struct.pack("<II", len(s), 0x4E4F534A) + s
                + struct.pack("<II", len(data), 0x004E4942) + data)
    print("wrote", out, count, "triangles", os.path.getsize(out) // 1024, "KB")


def slide():
    """How far planted feet stray from the ground's speed, for a check."""
    for name, c in (("walk", WALK), ("run", RUN)):
        at, z, y = cycle(**c), [], []
        for k in range(241):
            t = k / 240
            if t > c["ground"] * .55 or t < c["ground"] * .16:
                continue
            p = at(t)
            q, pos = p["Hips"], p["at"].copy()
            for b in ("LeftUpperLeg", "LeftLowerLeg", "LeftFoot"):
                pos = pos + spin(q, AT[b] - AT[UP[b]])
                q = mul(q, p[b])
            z.append((t * c["period"], pos[2])); y.append(pos[1])
        z = np.array(z)
        print(name, "planted foot goes back at %.2f m/s, ground %.2f; ankle height %.3f to %.3f" % (-np.polyfit(z[:, 0], z[:, 1], 1)[0], c["speed"], min(y), max(y)))


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "templates", "third-person", "assets", "mannequin.glb"))
    slide()
