"""New Project template pictures.

Each template gets two pictures: tpl_<id>_card.png for its card in the
template grid (wide) and tpl_<id>.png for the details panel (taller). Both
are drawn at 2x and downscaled, with rounded corners baked into the alpha so
the editor can blit them straight onto a card. The full games use a screenshot
from icons/template_shots, cropped to the part worth seeing.

Run: python icons/make_template_previews.py
"""

import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SS = 2  # supersample

# (width, height, corner radius) of each picture at 1.5x the editor size.
SIZES = {"_card": (444, 150, 12), "": (468, 255, 12)}


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def vgrad(d, x0, y0, x1, y1, top, bot):
    for y in range(int(y0), int(y1)):
        t = (y - y0) / max(1, (y1 - y0 - 1))
        d.line([(x0, y), (x1, y)], fill=lerp(top, bot, t))


def empty2d(w, h):
    im = Image.new("RGB", (w, h), (26, 27, 30))
    d = ImageDraw.Draw(im, "RGBA")
    g = max(8, h // 9)
    r = max(1, w // 400)
    for gx in range(g // 2, w, g):
        for gy in range(g // 2, h, g):
            d.ellipse([gx - r, gy - r, gx + r, gy + r], fill=(66, 68, 74))
    lw = max(1, w // 300)
    d.line([(w / 2, 0), (w / 2, h)], fill=(150, 80, 80, 140), width=lw)
    d.line([(0, h / 2), (w, h / 2)], fill=(80, 150, 96, 140), width=lw)
    # camera frame (16:9) with corner ticks
    fh = h * 0.5
    fw = fh * 16 / 9
    x0, y0, x1, y1 = w / 2 - fw / 2, h / 2 - fh / 2, w / 2 + fw / 2, h / 2 + fh / 2
    d.rectangle([x0, y0, x1, y1], outline=(140, 162, 204), width=max(2, w // 220))
    t = fh * 0.16
    cw = max(3, w // 110)
    for (cx, cy, sx, sy) in [(x0, y0, 1, 1), (x1, y0, -1, 1), (x0, y1, 1, -1), (x1, y1, -1, -1)]:
        d.line([(cx, cy), (cx + t * sx, cy)], fill=(190, 206, 236), width=cw)
        d.line([(cx, cy), (cx, cy + t * sy)], fill=(190, 206, 236), width=cw)
    return im


def empty3d(w, h):
    im = Image.new("RGB", (w, h))
    d = ImageDraw.Draw(im, "RGBA")
    hz = h * 0.56
    vgrad(d, 0, 0, w, hz, (78, 118, 178), (176, 200, 226))
    vgrad(d, 0, hz, w, h, (92, 94, 98), (52, 53, 56))
    # soft sun glow
    sx, sy, sr = w * 0.8, h * 0.2, h * 0.22
    for k in range(24, 0, -1):
        rr = sr * k / 24
        a = int(10 + 4 * (24 - k))
        d.ellipse([sx - rr, sy - rr, sx + rr, sy + rr], fill=(255, 246, 222, min(255, a // 3)))
    d.ellipse([sx - sr * 0.22, sy - sr * 0.22, sx + sr * 0.22, sy + sr * 0.22], fill=(255, 250, 236))
    # perspective floor grid
    lc = (118, 120, 126, 150)
    lw = max(1, w // 320)
    vx = w / 2
    for i in range(-16, 17):
        d.line([(vx + i * w * 0.018, hz), (vx + i * w * 0.15, h)], fill=lc, width=lw)
    for k in range(1, 10):
        y = hz + (h - hz) * (k / 9) ** 1.8
        d.line([(0, y), (w, y)], fill=lc, width=lw)
    # cube with contact shadow, lit from the sun side
    s = h * 0.24
    dep = s * 0.42
    bx, by = w * 0.5 - s * 0.62, h * 0.52
    d.ellipse([bx - s * 0.25, by + s * 0.82, bx + s * 1.75, by + s * 1.18], fill=(0, 0, 0, 80))
    top = [(bx, by), (bx + s, by), (bx + s + dep, by - dep * 0.6), (bx + dep, by - dep * 0.6)]
    side = [(bx + s, by), (bx + s + dep, by - dep * 0.6), (bx + s + dep, by + s - dep * 0.6), (bx + s, by + s)]
    d.polygon(top, fill=(232, 234, 240))
    d.polygon(side, fill=(198, 200, 208))
    d.rectangle([bx, by, bx + s, by + s], fill=(150, 154, 164))
    return im


def shot(name, card, panel):
    """A screenshot cropped to a box; the height follows from the picture's shape."""
    def draw(w, h):
        im = Image.open(os.path.join(HERE, "template_shots", name + ".png")).convert("RGB")
        x0, y0, x1 = card if w / h > 2.4 else panel  # shares of the width, height, width
        x0, y0, x1 = x0 * im.width, y0 * im.height, x1 * im.width
        return im.crop((int(x0), int(y0), int(x1), int(y0 + (x1 - x0) * h / w))).resize((w, h), Image.LANCZOS)
    return draw


KINDS = {
    "empty2d": empty2d,
    "empty3d": empty3d,
    "topple": shot("topple", (0.08, 0.42, 0.92), (0.1, 0.145, 0.9)),
    "marble-run": shot("marble-run", (0.2, 0.36, 0.8), (0.2, 0.1, 0.8)),
}


def round_corners(im, rad):
    m = Image.new("L", im.size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, im.size[0] - 1, im.size[1] - 1], radius=rad, fill=255)
    out = im.convert("RGBA")
    out.putalpha(m)
    return out


def main():
    for kid, fn in KINDS.items():
        for suffix, (w, h, rad) in SIZES.items():
            big = fn(w * SS, h * SS)
            big = round_corners(big, rad * SS)
            im = big.resize((w, h), Image.LANCZOS)
            path = os.path.join(HERE, "tpl_%s%s.png" % (kid, suffix))
            im.save(path)
            print("wrote", path)


if __name__ == "__main__":
    main()
