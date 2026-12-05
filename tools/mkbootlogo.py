#!/usr/bin/env python3
"""Render the XinM_OS UEFI boot splash and export raw BGRA frames.

The layout is described in 1920x1080 design units and scaled by height so the
4:3 asset (1024x768) keeps the same optical weight instead of being stretched.

Usage:
    python3 tools/mkbootlogo.py                 # all three sizes + preview
    python3 tools/mkbootlogo.py --only 1920
"""
import argparse
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

DESIGN_W, DESIGN_H = 1920, 1080
FONT_BOLD = "/usr/share/fonts/truetype/lato/Lato-Bold.ttf"
FONT_LIGHT = "/usr/share/fonts/truetype/lato/Lato-Light.ttf"
S = 2  # supersampling factor

# Palette
BG_TOP = (26, 8, 38)
BG_MID = (43, 14, 64)
BG_BOT = (16, 5, 28)
GLOW = (124, 58, 237)
VIGNETTE = (8, 3, 14)
TILE_TOP = (168, 85, 247)
TILE_BOT = (76, 29, 149)
TEXT_MAIN = (248, 245, 255)
TEXT_OS = (210, 190, 245)
NODE = (221, 196, 255)
TRACK = (60, 28, 92)
FILL = (168, 85, 247)

# Layout in 1920x1080 design units
ICON_SIZE = 240
ICON_TOP = 270
ICON_RADIUS = 62
MARK_SCALE = 0.3375
MARK_STROKE = 17
NODE_OFFSET = 22
NODE_HALF = 9.5
WORDMARK_SIZE = 110
WORDMARK_TOP = 585
WORDMARK_GAP = 18
BAR_X = 745
BAR_Y = 964
BAR_W = 430
BAR_H = 4


def background(w, h):
    y = np.linspace(0, 1, h)[:, None]
    top, mid, bot = (np.array(c, dtype=np.float32) for c in (BG_TOP, BG_MID, BG_BOT))
    bg = np.zeros((h, w, 3), dtype=np.float32)
    for c in range(3):
        bg[:, :, c] = np.where(
            y < 0.5,
            top[c] + (mid[c] - top[c]) * (y / 0.5),
            mid[c] + (bot[c] - mid[c]) * ((y - 0.5) / 0.5),
        )
    rng = np.random.default_rng(7)
    bg += rng.normal(0, 0.7, (h, w, 1))
    img = Image.fromarray(bg.clip(0, 255).astype(np.uint8), "RGB").convert("RGBA")

    glow = Image.new("L", (w, h), 0)
    ImageDraw.Draw(glow).ellipse(
        [w // 2 - int(w * 0.29), int(h * 0.148), w // 2 + int(w * 0.29), int(h * 0.861)],
        fill=85,
    )
    glow = glow.filter(ImageFilter.GaussianBlur(max(w, h) * 0.125))
    img = Image.composite(Image.new("RGBA", (w, h), GLOW + (255,)), img, glow.point(lambda v: int(v * 0.5)))

    vig = Image.new("L", (w, h), 0)
    ImageDraw.Draw(vig).ellipse(
        [-int(w * 0.31), -int(h * 0.46), w + int(w * 0.31), h + int(h * 0.46)], fill=255
    )
    vig = vig.filter(ImageFilter.GaussianBlur(max(w, h) * 0.167))
    return Image.composite(Image.new("RGBA", (w, h), VIGNETTE + (255,)), img, vig.point(lambda v: int((255 - v) * 0.45)))


def tile(size, radius):
    arr = np.zeros((size, size, 4), dtype=np.uint8)
    for yy in range(size):
        t = yy / (size - 1)
        t = t * t * (3 - 2 * t)
        arr[yy, :, :3] = [int(TILE_TOP[i] + (TILE_BOT[i] - TILE_TOP[i]) * t) for i in range(3)]
        arr[yy, :, 3] = 255
    im = Image.fromarray(arr, "RGBA")
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, size - 1, size - 1], radius=radius, fill=255)
    im.putalpha(mask)
    return im


def drop_shadow(canvas, box, radius, blur, alpha=150):
    sh = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    ImageDraw.Draw(sh).rounded_rectangle(box, radius=radius, fill=(0, 0, 0, alpha))
    return Image.alpha_composite(canvas, sh.filter(ImageFilter.GaussianBlur(blur)))


def m_points(cx, cy, scale, width):
    pts = [
        (cx - 120 * scale, cy + 100 * scale),
        (cx - 120 * scale, cy - 100 * scale),
        (cx, cy + 40 * scale),
        (cx + 120 * scale, cy - 100 * scale),
        (cx + 120 * scale, cy + 100 * scale),
    ]
    return pts, int(width)


def polyline(d, pts, width, fill):
    for a, b in zip(pts, pts[1:]):
        d.line([a, b], fill=fill, width=width)
        r = width // 2
        for p in (a, b):
            d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=fill)


def render(w, h, progress=0.0):
    """Render one frame at w x h. progress is 0.0-1.0 of the bar fill."""
    k = h / DESIGN_H  # uniform scale keyed to height
    cw, ch = w * S, h * S
    canvas = background(cw, ch)

    icon = int(ICON_SIZE * k * S)
    radius = int(ICON_RADIUS * k * S)
    mx = (w * S - icon) // 2
    my = int(ICON_TOP * k * S)

    canvas = drop_shadow(canvas, [mx, my, mx + icon, my + icon], radius, int(38 * k * S))
    canvas.alpha_composite(tile(icon, radius), (mx, my))

    hl = Image.new("RGBA", (icon, icon), (0, 0, 0, 0))
    ImageDraw.Draw(hl).rounded_rectangle([0, 0, icon, icon], radius=radius, fill=(255, 255, 255, 20))
    canvas.alpha_composite(hl.filter(ImageFilter.GaussianBlur(6 * k * S)), (mx, my))

    d = ImageDraw.Draw(canvas)
    ccx, ccy = mx + icon // 2, my + icon // 2
    pts, stroke = m_points(ccx, ccy, MARK_SCALE * k * S, MARK_STROKE * k * S)
    polyline(d, pts, stroke, (255, 255, 255, 245))

    # small diamond at the base of the V, matching the approved mark
    ncy = ccy + NODE_OFFSET * k * S
    nh = NODE_HALF * k * S
    d.polygon([(ccx, ncy - nh), (ccx + nh, ncy), (ccx, ncy + nh), (ccx - nh, ncy)], fill=NODE + (255,))

    f1 = ImageFont.truetype(FONT_BOLD, int(WORDMARK_SIZE * k * S))
    f2 = ImageFont.truetype(FONT_LIGHT, int(WORDMARK_SIZE * k * S))
    w1 = d.textlength("XinM", font=f1)
    w2 = d.textlength("OS", font=f2)
    gap = WORDMARK_GAP * k * S
    x = (cw - (w1 + w2 + gap)) // 2
    y = int(WORDMARK_TOP * k * S)
    d.text((x, y), "XinM", font=f1, fill=TEXT_MAIN + (255,))
    d.text((x + w1 + gap, y), "OS", font=f2, fill=TEXT_OS + (255,))

    if progress > 0:
        barw, barh = BAR_W * k * S, max(2, int(BAR_H * k * S))
        bx, by = int(round((cw - barw) / 2)), int(BAR_Y * k * S)
        # the track is already baked into the background asset, so only fill here
        fillw = int(barw * progress)
        d.rounded_rectangle([bx, by, bx + fillw, by + barh], radius=barh // 2, fill=FILL + (255,))

    return canvas.resize((w, h), Image.LANCZOS).convert("RGB")


def render_track(w, h):
    """Background with icon + wordmark + empty progress track, no fill."""
    img = render(w, h, 0.0)
    d = ImageDraw.Draw(img)
    k = h / DESIGN_H
    barw, barh = BAR_W * k, max(2, int(round(BAR_H * k)))
    # centre on width so 4:3 keeps the same optical balance as 16:9
    bx, by = int(round((w - barw) / 2)), int(BAR_Y * k)
    d.rounded_rectangle([bx, by, bx + barw, by + barh], radius=barh // 2, fill=TRACK)
    return img


def export(img, path):
    """Write a straight BGRA8 buffer, matching the UEFI framebuffer order."""
    arr = np.asarray(img, dtype=np.uint8)
    bgra = np.empty((img.height, img.width, 4), dtype=np.uint8)
    bgra[:, :, 0] = arr[:, :, 2]
    bgra[:, :, 1] = arr[:, :, 1]
    bgra[:, :, 2] = arr[:, :, 0]
    bgra[:, :, 3] = 255
    bgra.tofile(path)
    return os.path.getsize(path)


ASSET_NAMES = {
    (1920, 1080): "bootlogo1920.bgra",
    (1280, 720): "bootlogo1280.bgra",
    (1280, 800): "bootlogo1280x800.bgra",
    (1024, 768): "bootlogo1024.bgra",
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", type=int, default=0, help="limit to one width")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "bootloader", "assets"))
    args = ap.parse_args()

    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    targets = [(1920, 1080), (1280, 800), (1280, 720), (1024, 768)]
    for w, h in targets:
        if args.only and w != args.only:
            continue
        frame = render_track(w, h)
        png = os.path.join(out, f"bootlogo-static-{w}x{h}.png")
        frame.save(png)
        size = export(frame, os.path.join(out, ASSET_NAMES[(w, h)]))
        print(f"{w}x{h}: {png}  bgra={size} bytes  expected={w*h*4}")


if __name__ == "__main__":
    main()
