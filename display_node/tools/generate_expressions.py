#!/usr/bin/env python3
"""Render the six looping WebP expressions. Requires Pillow with WebP support."""

import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

SIZE = (800, 480)
FRAME_MS = 50
ASSETS = Path(__file__).resolve().parents[1] / "assets"


def stroke(draw, points, width, opacity):
    points = [(round(x * 2), round(y * 2)) for x, y in points]
    draw.line(points, fill=opacity, width=round(width * 2), joint="curve")
    radius = width
    for x, y in (points[0], points[-1]):
        draw.ellipse((x - radius, y - radius, x + radius, y + radius),
                     fill=opacity)


def arc(draw, x, y, rx, ry, start, end, width, opacity=255):
    points = []
    for step in range(65):
        a = math.radians(start + (end - start) * step / 64)
        points.append((x + rx * math.cos(a), y + ry * math.sin(a)))
    stroke(draw, points, width, opacity)


def dot(draw, x, y, radius, opacity=255):
    draw.ellipse(tuple(round(v * 2) for v in
                       (x - radius, y - radius, x + radius, y + radius)),
                 fill=opacity)


def blink(t, center):
    distance = abs((t - center + 0.5) % 1 - 0.5)
    return 1.0 - 0.94 * math.exp(-((distance / 0.021) ** 2))


def render(name, t):
    mask = Image.new("L", (SIZE[0] * 2, SIZE[1] * 2))
    draw = ImageDraw.Draw(mask)
    phase = math.tau * t
    breathe = math.sin(phase)
    # The thinking loop contains two cycles of the speaking eye motion.
    eye_breathe = math.sin(2 * phase) if name == "thinking" else breathe
    eye_y = 223 + 2 * eye_breathe
    if name in ("thinking", "speaking"):
        eye_y -= 8
    for side in (-1, 1):
        x = 400 + side * 150
        if name == "quiet":
            arc(draw, x, 199 + 2 * breathe, 53, 29, 29, 151, 11, 203)
        else:
            y = eye_y
            if name == "muted":
                y -= 11
            openness = blink(t, 0.82) if name in ("idle", "muted") else 1.0
            radius = 43 + 1.8 * eye_breathe
            arc(draw, x, y, radius, radius * openness, 0, 360, 13,
                213 if name == "muted" else 255)

    if name in ("idle", "quiet"):
        arc(draw, 400, 252 + 3 * breathe, 40 if name == "idle" else 35,
            25 + 2 * breathe, 23, 157, 8, 255 if name == "idle" else 202)
    elif name == "listening":
        arc(draw, 400, 280, 16 + 2 * breathe, 16 + 2 * breathe, 0, 360, 6)
        for side in (-1, 1):
            for index in range(2):
                wave = (1 + math.sin(2 * phase - index * 1.7)) / 2
                direction = 0 if side == 1 else 180
                arc(draw, 400 + side * 196, 226, 38 + 22 * index + 3 * wave,
                    34 + 21 * index + 3 * wave, direction - 47,
                    direction + 47, 7, round(52 + 196 * wave))
    elif name == "thinking":
        for index in range(3):
            wave = max(0, math.cos(phase - index * math.tau / 3)) ** 2
            dot(draw, 365 + index * 35, 274 - 18 * wave, 7 + 2 * wave,
                round(86 + 169 * wave))
    elif name == "speaking":
        for index, amplitude in enumerate((25, 42, 25)):
            pulse = 0.28 + 0.72 * abs(math.sin(phase - index * 1.17))
            half = amplitude * pulse
            x = 400 + (index - 1) * 30
            stroke(draw, [(x, 264 - half), (x, 264 + half)], 11, 255)
    elif name == "muted":
        stroke(draw, [(375, 265), (425, 265)], 9, 211)
        icon = round(205 + 38 * breathe)
        stroke(draw, [(602, 309), (584, 293), (569, 293), (569, 276),
                      (582, 276), (606, 256), (606, 285)], 6, icon)
        stroke(draw, [(573, 258), (621, 308)], 7, icon)

    mask = mask.resize(SIZE, getattr(Image, "Resampling", Image).LANCZOS)
    glow = mask.filter(ImageFilter.GaussianBlur(11))
    blue = ImageChops.add(mask.point(lambda x: round(x * 0.97)),
                          glow.point(lambda x: round(x * 0.65)))
    green = ImageChops.add(mask.point(lambda x: round(x * 0.91)),
                           glow.point(lambda x: round(x * 0.67)))
    red = mask.point(lambda x: round(x * 0.18))
    return Image.merge("RGB", (red, green, blue))


def main():
    frame_counts = {"idle": 88, "listening": 46, "thinking": 50,
                    "speaking": 25, "quiet": 90, "muted": 80}
    for name, count in frame_counts.items():
        frames = [render(name, index / count) for index in range(count)]
        frames[0].save(ASSETS / f"{name}.webp", save_all=True,
                       append_images=frames[1:], duration=FRAME_MS, loop=0,
                       lossless=name == "thinking", quality=88, method=4)


if __name__ == "__main__":
    main()
