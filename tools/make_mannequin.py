"""The character of the Third Person template: a jointed mannequin.

Everything about it is worked out here, the body, the skeleton and the
animations, so it belongs to Eyescire Engine and is under its MIT License.

Run: python tools/make_mannequin.py [out.glb]

Meters, y up, it looks along +z and its left is +x. All bones rest without a
turn, so a turn about x swings a limb: minus is forward, plus is back.
"""

import json
import math
import os
import struct
import sys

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

# ----- body: every part is a smooth tube with closed ends, stuck to one bone ----
parts = {PINK: [], JOINT: []}     # (points, triangles, bone)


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


def tube(bone, mat, rows, turn=None, move=(0, 0, 0), rings=26, around=28, square=2.0, cap=0.5):
    """rows: (along, middle x, middle z, half width, half depth front, half depth back).
    The tube runs up y; turn (3x3) and move put it elsewhere. cap: how long the
    round ends are, as a share of the end's own size."""
    r = np.array(sorted(rows), float)
    a0, a1 = r[0, 0], r[-1, 0]
    c0, c1 = cap * min(r[0, 3:].min(), (a1 - a0) * .5), cap * min(r[-1, 3:].min(), (a1 - a0) * .5)
    u = [a0 + c0 * (1 - math.cos(k)) for k in np.linspace(0, math.pi / 2, 7)[1:]]
    u += list(np.linspace(a0 + c0, a1 - c1, rings)[1:-1])
    u += [a1 - c1 * (1 - math.cos(k)) for k in np.linspace(math.pi / 2, 0, 7)[:-1]]
    u = np.array(u)
    v = [smooth(r[:, 0], r[:, k], u) for k in range(1, 6)]
    shrink = np.ones(len(u))
    for i, y in enumerate(u):
        if y < a0 + c0:
            shrink[i] = math.sqrt(max(0, 1 - ((a0 + c0 - y) / c0) ** 2))
        if y > a1 - c1:
            shrink[i] = math.sqrt(max(0, 1 - ((y - a1 + c1) / c1) ** 2))
    pts = []
    for i, y in enumerate(u):
        for k in range(around):
            t = 2 * math.pi * k / around
            c, s = math.cos(t), math.sin(t)
            q = (abs(c) ** square + abs(s) ** square) ** (-1 / square) if square != 2 else 1
            depth = v[3][i] if s > 0 else v[4][i]
            pts.append((v[0][i] + c * q * v[2][i] * shrink[i], y, v[1][i] + s * q * depth * shrink[i]))
    n = len(pts)
    pts += [(v[0][0], a0, v[1][0]), (v[0][-1], a1, v[1][-1])]
    tri = []
    for i in range(len(u) - 1):
        for k in range(around):
            a, b = i * around + k, i * around + (k + 1) % around
            tri += [(a, a + around, b), (b, a + around, b + around)]
    last = (len(u) - 1) * around
    for k in range(around):
        tri += [(n, k, (k + 1) % around), (n + 1, last + (k + 1) % around, last + k)]
    p = np.array(pts)
    if turn is not None:
        p = p @ np.asarray(turn).T
    parts[mat].append((p + np.array(move, float), np.array(tri), bone))


def ball(bone, r, at, squash=(1, 1, 1)):
    x, y, z = squash
    tube(bone, JOINT, [(-r * y, 0, 0, r * x, r * z, r * z), (r * y, 0, 0, r * x, r * z, r * z)], move=at, cap=1.0, rings=3, around=22)


def turn_x(d):
    c, s = math.cos(math.radians(d)), math.sin(math.radians(d))
    return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])


def turn_z(d):
    c, s = math.cos(math.radians(d)), math.sin(math.radians(d))
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])


def body():
    # hips, waist and chest
    tube("Hips", PINK, [(0.835, 0, 0.0, .085, .070, .085), (0.89, 0, 0, .150, .092, .118), (0.945, 0, 0, .163, .098, .122),
                        (1.0, 0, 0, .148, .096, .102), (1.068, 0, 0, .128, .088, .086)], cap=.22, square=2.25)
    tube("Spine", JOINT, [(1.0, 0, 0, .108, .072, .070), (1.10, 0, 0, .100, .070, .066), (1.24, 0, 0, .112, .076, .072)], cap=.3)
    tube("Spine", PINK, [(1.076, 0, 0, .122, .086, .080), (1.125, 0, 0, .123, .088, .081), (1.180, 0, 0, .130, .091, .086)], cap=.2, square=2.3, rings=12)
    tube("Chest", PINK, [(1.188, 0, -.005, .134, .093, .087), (1.25, 0, -.008, .150, .106, .098), (1.33, 0, -.012, .168, .117, .108),
                         (1.40, 0, -.018, .172, .106, .104), (1.455, 0, -.022, .140, .082, .086), (1.512, 0, -.022, .066, .058, .060)], cap=.3, square=2.35, rings=34, around=36)
    # neck and head
    tube("Neck", JOINT, [(1.47, 0, -.022, .058, .054, .054), (1.53, 0, -.016, .053, .052, .052), (1.61, 0, -.006, .052, .050, .052)], cap=.3)
    tube("Head", PINK, [(1.538, 0, .026, .040, .046, .050), (1.575, 0, .014, .063, .080, .078), (1.63, 0, .004, .077, .095, .096),
                        (1.695, 0, 0, .084, .099, .108), (1.75, 0, -.004, .077, .088, .098), (1.80, 0, -.008, .050, .060, .066)], cap=1.0, square=2.15, rings=34, around=36)

    for side, s in (("Left", 1), ("Right", -1)):
        ax, az, lx = s * .204, -.015, s * .092
        n = side + "UpperArm"
        ball(n, .050, AT[n] + (-s * .012, 0, 0))
        tube(n, PINK, [(1.175, ax, az, .036, .038, .038), (1.23, ax, az, .043, .046, .044), (1.31, ax, az, .047, .049, .048),
                       (1.40, ax + s * .006, az, .058, .060, .060), (1.488, ax + s * .002, az, .046, .050, .050)], cap=1.0)
        n = side + "LowerArm"
        ball(n, .037, AT[n])
        tube(n, PINK, [(.915, ax, az, .023, .026, .026), (.97, ax, az, .029, .031, .031), (1.05, ax, az, .038, .040, .038),
                       (1.105, ax, az, .036, .038, .036)], cap=.6)
        # hand: the palm looks at the thigh, the fingers curl a little forward
        n = side + "Hand"
        ball(n, .022, AT[n])
        tube(n, PINK, [(.795, ax, az + .004, .013, .041, .037), (.83, ax, az + .003, .017, .043, .038), (.872, ax, az, .018, .027, .026)], cap=.7, square=2.5, rings=12)
        for k, (fz, ln) in enumerate(((.034, .074), (.013, .083), (-.008, .078), (-.028, .062))):
            y = .800
            tube(n, PINK, [(y - ln, ax - s * .020, az + fz + .006, .0072, .0075, .0075), (y - ln * .5, ax - s * .007, az + fz + .002, .0085, .009, .009),
                           (y + .008, ax, az + fz, .0095, .010, .010)], cap=.95, rings=10, around=12)
        tube(n, PINK, [(-.066, 0, 0, .008, .0085, .0085), (-.03, 0, 0, .0105, .011, .011), (.008, 0, 0, .012, .013, .013)],
             turn=turn_x(-38) @ turn_z(-s * 10), move=(ax - s * .004, .848, az + .030), cap=.95, rings=10, around=12)

        n = side + "UpperLeg"
        ball(n, .058, AT[n])
        tube(n, PINK, [(.548, lx, .004, .049, .054, .050), (.62, lx, .004, .060, .066, .060), (.74, lx, .004, .074, .080, .076),
                       (.85, lx, 0, .081, .087, .092), (.965, lx - s * .002, 0, .062, .074, .080)], cap=1.0, rings=30)
        n = side + "LowerLeg"
        ball(n, .047, AT[n] + (0, 0, .002))
        tube(n, PINK, [(.115, lx, 0, .031, .033, .034), (.20, lx, 0, .036, .037, .044), (.32, lx, -.002, .050, .046, .064),
                       (.40, lx, 0, .052, .049, .062), (.466, lx, .004, .046, .048, .048)], cap=.6, rings=30)
        # foot: these tubes run forward, so along is z and depth front is up
        n = side + "Foot"
        ball(n, .034, AT[n] + (0, .004, 0))
        fwd = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0]], float)
        flip = np.array([[-1, 0, 0], [0, 0, 1], [0, 1, 0]], float)
        tube(n, PINK, [(-.068, 0, .036, .028, .026, .036), (-.03, 0, .038, .034, .040, .038), (.02, 0, .034, .036, .042, .034),
                       (.075, 0, .026, .041, .030, .026), (.118, 0, .022, .045, .020, .022)], turn=flip, move=(lx, 0, 0), cap=.6, square=2.4)
        tube(side + "Toes", PINK, [(.124, 0, .021, .045, .018, .021), (.155, 0, .018, .043, .015, .018), (.192, 0, .015, .032, .011, .015)],
             turn=flip, move=(lx, 0, 0), cap=.8, square=2.5, rings=12)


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
    body()
    data, views, accs = bytearray(), [], []

    def add(arr, kind, ctype, target=None):
        while len(data) % 4:
            data.append(0)
        a = np.asarray(arr, {5126: "<f4", 5125: "<u4", 5123: "<u2", 5121: "<u1"}[ctype])
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": a.nbytes, **({"target": target} if target else {})})
        data.extend(a.tobytes())
        acc = {"bufferView": len(views) - 1, "componentType": ctype, "count": len(a), "type": kind}
        if kind in ("VEC3", "SCALAR") and ctype == 5126:
            f = a.reshape(len(a), -1)
            acc["min"], acc["max"] = [float(x) for x in f.min(0)], [float(x) for x in f.max(0)]
        accs.append(acc)
        return len(accs) - 1

    prims, count = [], 0
    for mat in (PINK, JOINT):
        P, N, J, T, base = [], [], [], [], 0
        for p, tri, bone in parts[mat]:
            f = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
            if np.einsum("ij,ij->", p[tri[:, 0]] - p.mean(0), f) < 0:      # inside out
                tri, f = tri[:, ::-1], -f
            n = np.zeros_like(p)
            for k in range(3):
                np.add.at(n, tri[:, k], f)
            P.append(p); N.append(n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12))
            J.append(np.tile([INDEX[bone], 0, 0, 0], (len(p), 1))); T.append(tri + base); base += len(p)
        P, N, J, T = map(np.concatenate, (P, N, J, T))
        count += len(T)
        prims.append({"attributes": {"POSITION": add(P, "VEC3", 5126, 34962), "NORMAL": add(N, "VEC3", 5126, 34962),
                                     "JOINTS_0": add(J, "VEC4", 5121, 34962), "WEIGHTS_0": add(np.tile([1, 0, 0, 0], (len(P), 1)), "VEC4", 5126, 34962)},
                      "indices": add(T.reshape(-1), "SCALAR", 5125, 34963), "material": mat})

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

    def color(r, g, b):
        return [round(((c / 255 + .055) / 1.055) ** 2.4, 4) for c in (r, g, b)] + [1]
    doc = {"asset": {"version": "2.0", "generator": "Eyescire Engine tools/make_mannequin.py", "copyright": "Eyescire Engine contributors, MIT License"},
           "scene": 0, "scenes": [{"nodes": [0, len(BONES)]}], "nodes": nodes, "skins": [skin], "animations": anims,
           "meshes": [{"name": "Mannequin", "primitives": prims}],
           "materials": [{"name": "Shell", "pbrMetallicRoughness": {"baseColorFactor": color(224, 134, 120), "metallicFactor": 0, "roughnessFactor": .42}},
                         {"name": "Joints", "pbrMetallicRoughness": {"baseColorFactor": color(122, 70, 64), "metallicFactor": 0, "roughnessFactor": .55}}],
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
