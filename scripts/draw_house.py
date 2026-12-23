#!/usr/bin/env python3
"""Draw web/house.webp, the picture behind the power-flow hero on the Dashboard.

Drawn from scratch by TRIX (no third-party artwork). The flow dots in web/app.js
(HERO_PATHS, in the 400x620 hero space) run along the wires drawn here, so the
wires below are those same paths mapped into picture pixels:
    the picture sits at x = 16, y = 143 in hero units, 368 units wide,
    so picture px = (unit - offset) * 800 / 368.
Change HERO_PATHS and this file together.

    python3 scripts/draw_house.py        # writes web/house.webp
"""
from pathlib import Path

from PIL import Image, ImageDraw

W, H = 800, 674
S = 3  # supersampling
K = 800 / 368


def px(u):
    return ((u[0] - 16) * K, (u[1] - 143) * K)


# keep in step with HERO_PATHS in web/app.js
PATHS = {
    "pv": [[154, 212], [181, 259], [177, 288], [185, 301], [214, 329], [224, 337]],
    "load": [[232, 350], [252, 356], [290, 360]],
    "batt": [[229, 352], [230, 360], [228, 372]],
    "grid": [[342, 264], [344, 300], [290, 345]],
}

img = Image.new("RGBA", (W * S, H * S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)


def P(pts):
    return [(x * S, y * S) for x, y in pts]


def rect(x0, y0, x1, y1, fill, outline=None, w=0, r=0):
    box = [x0 * S, y0 * S, x1 * S, y1 * S]
    if r:
        d.rounded_rectangle(box, radius=r * S, fill=fill, outline=outline, width=w * S)
    else:
        d.rectangle(box, fill=fill, outline=outline, width=w * S)


def line(pts, fill, w):
    d.line(P(pts), fill=fill, width=int(w * S), joint="curve")
    for x, y in pts:  # round the ends
        rr = w * S / 2
        d.ellipse([x * S - rr, y * S - rr, x * S + rr, y * S + rr], fill=fill)


WALL, WALL_SHADE, TRIM = "#f3efe7", "#e2dccf", "#3b4856"
GLASS, GLASS_LIT = "#9cc7e4", "#ffe3a3"
PANEL, PANEL_LINE = "#1f3b5c", "#5f86ad"
CABLE = "#2c3440"
GREEN, GREEN_D = "#8cc084", "#5f9a63"

# ground slab
d.polygon(P([(120, 632), (690, 632), (720, 652), (90, 652)]), fill="#d9d4c8")

# trees and bush (behind)
d.ellipse(P([(60, 430), (190, 600)]), fill=GREEN)
d.ellipse(P([(95, 380), (200, 520)]), fill=GREEN_D)
rect(124, 560, 136, 636, "#7a5a3c")
d.ellipse(P([(600, 590), (690, 645)]), fill=GREEN_D)

# house body: two storeys, flat roof
rect(190, 232, 620, 636, WALL)
rect(190, 232, 230, 636, WALL_SHADE)          # side return
rect(180, 216, 632, 234, TRIM)               # roof cap
rect(190, 428, 620, 438, WALL_SHADE)          # floor band

# upper windows
for x in (250, 490):
    rect(x, 270, x + 96, 380, TRIM)
    rect(x + 6, 276, x + 90, 374, GLASS)
    rect(x + 45, 276, x + 51, 374, TRIM)
# lower: big living window (lit) and door
rect(250, 470, 400, 590, TRIM)
rect(256, 476, 394, 584, GLASS_LIT)
rect(322, 476, 328, 584, TRIM)
rect(500, 500, 560, 636, "#8a5a3b")
d.ellipse(P([(548, 566), (554, 572)]), fill="#f2c14e")
rect(492, 492, 568, 500, TRIM)

# solar array on a frame above the roof
d.polygon(P([(222, 168), (478, 168), (508, 92), (252, 92)]), fill=PANEL)
for i in range(1, 4):  # columns
    t = i / 4
    x0, x1 = 222 + 256 * t, 252 + 256 * t
    d.line(P([(x0, 168), (x1, 92)]), fill=PANEL_LINE, width=2 * S)
d.line(P([(237, 130), (493, 130)]), fill=PANEL_LINE, width=2 * S)
d.polygon(P([(222, 168), (478, 168), (508, 92), (252, 92)]), outline="#c9d6e3", width=3 * S)
for x in (240, 460):
    rect(x, 168, x + 6, 216, "#7d8894")

# wires (the flow paths), drawn under the boxes they end in
for key in ("pv", "load", "batt", "grid"):
    line([px(p) for p in PATHS[key]], CABLE, 3.2)

# utility pole with crossarm and meter
rect(702, 236, 716, 640, "#8b6b4a")
rect(664, 252, 754, 262, "#6d5238")
for x in (672, 706, 740):
    d.ellipse(P([(x - 5, 240), (x + 5, 254)]), fill="#d9dee3")
rect(694, 330, 734, 372, "#e8ecef", TRIM, 2, 4)
rect(702, 340, 726, 352, "#9fb3c2")

# junction box on the array
rect(290, 140, 312, 160, "#e8ecef", TRIM, 2, 3)

# inverter on the wall, battery under it, consumer unit for the load
rect(426, 392, 480, 452, "#ffffff", TRIM, 3, 6)
rect(436, 404, 470, 420, "#2c3440")
d.ellipse(P([(449, 430), (457, 438)]), fill="#2fa98c")
rect(434, 466, 490, 544, "#e6ebee", TRIM, 3, 6)
rect(444, 478, 480, 486, "#2fa98c")
rect(444, 492, 480, 500, "#2fa98c")
rect(444, 506, 480, 514, "#c3d0d9")
rect(584, 452, 612, 494, "#ffffff", TRIM, 3, 4)
rect(590, 460, 606, 466, "#9fb3c2")

out = Path(__file__).resolve().parent.parent / "web" / "house.webp"
img.resize((W, H), Image.LANCZOS).save(out, "WEBP", quality=88, method=6)
print(out, out.stat().st_size, "bytes")
