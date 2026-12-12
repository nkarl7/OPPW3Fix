"""Draw the Nexus Mods header (header.png, 1300x372).

Everything is drawn from shapes and Windows fonts: no images or artwork from
the game or the series. Drawn at twice the size, then scaled down for smooth
edges. Needs Pillow:  python assets/nexus-mods/make_header.py
"""
import math
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1300, 372
S = 2  # supersampling
w, h = W * S, H * S
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "header.png")
FONTS = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")

GOLD = (232, 163, 61)
WHITE = (245, 247, 250)


def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), size * S)


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


# ---- background: blue gradient and glow ----------------------------------------
img = Image.new("RGB", (w, h))
px = ImageDraw.Draw(img)
top, mid, low = (6, 12, 30), (14, 34, 66), (22, 66, 98)
for y in range(h):
    t = y / (h - 1)
    c = lerp(top, mid, t / 0.6) if t < 0.6 else lerp(mid, low, (t - 0.6) / 0.4)
    px.line([(0, y), (w, y)], fill=c)

glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
g = ImageDraw.Draw(glow)
g.ellipse([int(-w * 0.10), int(h * 0.05), int(w * 0.55), int(h * 1.05)], fill=(40, 90, 150, 70))
glow = glow.filter(ImageFilter.GaussianBlur(90 * S))
img = Image.alpha_composite(img.convert("RGBA"), glow)

# ---- waves ---------------------------------------------------------------------
def wave(base, amp, length, phase, color, alpha):
    layer = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    pts = [(x, base + amp * math.sin(x / length + phase) + amp * 0.35 * math.sin(x / (length * 0.43) + phase * 1.7))
           for x in range(0, w + 8, 8)]
    d.polygon(pts + [(w, h), (0, h)], fill=color + (alpha,))
    d.line(pts, fill=(170, 220, 255, min(255, alpha // 2)), width=2 * S)
    return layer


for base, amp, length, phase, color, alpha in [
    (0.865, 7, 95, 0.0, (20, 64, 100), 210),
    (0.91, 8, 80, 1.9, (12, 44, 76), 235),
    (0.955, 9, 70, 3.4, (6, 24, 46), 255),
]:
    img = Image.alpha_composite(img, wave(int(h * base), amp * S, length * S, phase, color, alpha))


# ---- text ----------------------------------------------------------------------
# Nexus draws its own interface over the header: breadcrumb and mod name at the
# bottom left (from y ~215), the stats bar and buttons along the bottom (from
# y ~305), a Manage button top right. So the text sits right-aligned in the
# upper right, between y ~70 and ~245, clear of all of it.
def text_with_shadow(layer_img, xy, text, fnt, fill, shadow=(0, 0, 0, 170), blur=6, anchor="ls"):
    sh = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(sh).text((xy[0] + 3 * S, xy[1] + 4 * S), text, font=fnt, fill=shadow, anchor=anchor)
    sh = sh.filter(ImageFilter.GaussianBlur(blur * S))
    layer_img = Image.alpha_composite(layer_img, sh)
    ImageDraw.Draw(layer_img).text(xy, text, font=fnt, fill=fill, anchor=anchor)
    return layer_img


right = (W - 60) * S  # right edge of the text block
title = font("seguibl.ttf", 96)
part1, part2 = "OPPW3", "Fix"
base = 150 * S        # title baseline
img = text_with_shadow(img, (right, base), part2, title, GOLD, anchor="rs")
x1 = right - ImageDraw.Draw(img).textlength(part2, font=title)
img = text_with_shadow(img, (x1, base), part1, title, WHITE, anchor="rs")

sub = font("seguisb.ttf", 26) if os.path.exists(os.path.join(FONTS, "seguisb.ttf")) else font("segoeuib.ttf", 26)
img = text_with_shadow(img, (right - 2 * S, 192 * S), "All-in-one fix for ONE PIECE PIRATE WARRIORS 3", sub,
                       (214, 226, 240), blur=4, anchor="rs")

# feature pills, right-aligned under the subtitle
pill_font = font("segoeuib.ttf", 16)
labels = ["Native resolution", "High frame rates", "SMAA", "Sharper shadows", "In-game settings"]
d = ImageDraw.Draw(img)
pad, gap, ph = 13 * S, 10 * S, 32 * S
widths = [d.textlength(t, font=pill_font) + 2 * pad for t in labels]
x, y = right - (sum(widths) + gap * (len(labels) - 1)), 210 * S
# Centre the capital height on the pill, the same for every label (centring
# each label's own box moves it with its descenders, e.g. the g in "High").
cap = -pill_font.getbbox("H", anchor="ls")[1]
for label, pw in zip(labels, widths):
    pill = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(pill).rounded_rectangle([x, y, x + pw, y + ph], radius=ph // 2, fill=(8, 18, 36, 170),
                                           outline=GOLD + (220,), width=2 * S)
    img = Image.alpha_composite(img, pill)
    ImageDraw.Draw(img).text((x + pad, y + (ph + cap) / 2), label, font=pill_font, fill=WHITE, anchor="ls")
    x += pw + gap
print("pills start at x =", int((right - (sum(widths) + gap * (len(labels) - 1))) / S))

img = img.convert("RGB").resize((W, H), Image.LANCZOS)
img.save(OUT, optimize=True)
print(OUT, img.size)
