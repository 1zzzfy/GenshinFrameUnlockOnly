"""Compose the launcher's Ganyu theme from the official in-game artwork.

The transparent illustration is Ganyu's official gacha key visual, mirrored by
the public Enka.Network asset library:
https://enka.network/ui/UI_Gacha_AvatarImg_Ganyu.png

Everything except the character artwork (night sky, frost moon, celestial
rings, snow crystals, mist, sparkles and grounding light) is drawn procedurally
here. The finished RGB bitmap is embedded into FrameUnlocker.exe as RCDATA.
"""

from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "assets" / "ganyu_official.png"
OUTPUT = ROOT / "src" / "FrameUnlocker" / "background_ganyu.png"
PREVIEW = ROOT / "build" / "background_ganyu_preview.png"

# Final DIPs are 1180 x 720. Drawing at 2x keeps the embedded bitmap crisp on
# high-DPI displays while Direct2D downscales it into the design canvas.
SCALE = 2
WIDTH, HEIGHT = 1180 * SCALE, 720 * SCALE
MOON_X, MOON_Y = 512 * SCALE, 238 * SCALE
MOON_RADIUS = 166 * SCALE


def glow_layer(canvas: np.ndarray, cx: float, cy: float, rx: float, ry: float,
               color: tuple[int, int, int], strength: float) -> None:
    """Add a soft elliptical light to a float RGB canvas in-place."""
    yy, xx = np.ogrid[0:HEIGHT, 0:WIDTH]
    dx = (xx - cx) / rx
    dy = (yy - cy) / ry
    falloff = np.exp(-(dx * dx + dy * dy) * 2.2).astype(np.float32)
    col = np.asarray(color, dtype=np.float32)[None, None, :] / 255.0
    canvas += falloff[:, :, None] * col * strength


def make_sky() -> Image.Image:
    """Indigo Liyue night with a warm frost moon and cyan snow-mist light."""
    y = np.linspace(0.0, 1.0, HEIGHT, dtype=np.float32)[:, None]
    stops_y = np.array([0.00, 0.22, 0.46, 0.64, 0.82, 1.00], dtype=np.float32)
    stops_rgb = np.array(
        [
            [2, 6, 18],
            [5, 16, 36],
            [8, 30, 55],
            [7, 34, 60],
            [4, 20, 40],
            [1, 7, 17],
        ],
        dtype=np.float32,
    ) / 255.0
    rows = np.stack(
        [np.interp(y[:, 0], stops_y, stops_rgb[:, channel]) for channel in range(3)],
        axis=1,
    ).astype(np.float32)
    canvas = np.repeat(rows[:, None, :], WIDTH, axis=1)

    # Moonlight behind the head and a cool glacial bloom across the lower half.
    glow_layer(canvas, MOON_X, MOON_Y, 610, 540, (247, 216, 154), 0.51)
    glow_layer(canvas, 290, 1010, 850, 600, (26, 138, 188), 0.51)
    glow_layer(canvas, 1240, 1080, 680, 410, (35, 95, 181), 0.30)
    glow_layer(canvas, 690, 1100, 640, 350, (137, 214, 235), 0.18)
    glow_layer(canvas, 1068, 458, 390, 360, (140, 211, 255), 0.20)

    # Aurora veils: slow translucent ribbons of frozen light across the top.
    yy, xx = np.mgrid[0:HEIGHT, 0:WIDTH].astype(np.float32)
    u = xx / WIDTH
    v = yy / HEIGHT
    ribbon_a = np.exp(-((v - (0.20 + 0.075 * np.sin(u * 7.2 + 0.4))) / 0.070) ** 2)
    ribbon_b = np.exp(-((v - (0.46 + 0.085 * np.sin(u * 5.7 + 2.0))) / 0.090) ** 2)
    veil = (ribbon_a * 0.052 + ribbon_b * 0.024) * np.clip(1.15 - u * 0.9, 0.0, 1.0)
    canvas += veil[:, :, None] * np.array([0.35, 0.84, 1.00], dtype=np.float32)[None, None, :]

    # Fine snow-haze bands low in the frame.
    curtain = np.clip((v - 0.60) / 0.40, 0.0, 1.0)
    waves = 0.5 + 0.5 * np.sin(u * 21.0 * math.pi + 0.8)
    canvas += (curtain * waves)[:, :, None] * np.array(
        [0.018, 0.062, 0.082], dtype=np.float32
    )[None, None, :]

    # Deterministic fine grain avoids banding in the dark gradients.
    rng = np.random.default_rng(1205)
    canvas += rng.normal(0.0, 0.46 / 255.0, (HEIGHT, WIDTH, 1)).astype(np.float32)
    pixels = (np.clip(canvas, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    return Image.fromarray(pixels, "RGB").convert("RGBA")


def add_starfield(canvas: Image.Image) -> Image.Image:
    """Pinpoint stars and a few larger four-point ice diamonds."""
    rng = np.random.default_rng(114514)
    stars = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(stars)
    for _ in range(380):
        x = float(rng.uniform(0, WIDTH))
        y = float(rng.uniform(0, HEIGHT * 0.73))
        radius = float(rng.choice([0.8, 1.1, 1.4, 1.9, 2.5], p=[0.36, 0.30, 0.18, 0.11, 0.05])) * SCALE
        alpha = int(rng.uniform(35, 170))
        palette = [(223, 239, 255), (202, 230, 255), (255, 236, 194)]
        color = palette[int(rng.integers(0, len(palette)))]
        draw.ellipse((x - radius, y - radius, x + radius, y + radius), fill=(*color, alpha))
    soft = stars.filter(ImageFilter.GaussianBlur(1.8))
    canvas = Image.alpha_composite(canvas, soft)
    canvas = Image.alpha_composite(canvas, stars)

    glints = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glints)
    for x_dip, y_dip, size_dip, color, alpha in (
        (364, 92, 8, (225, 245, 255), 205),
        (690, 104, 6, (255, 232, 180), 185),
        (138, 356, 5, (255, 236, 190), 165),
        (666, 352, 5, (207, 242, 255), 185),
        (324, 414, 4, (255, 236, 195), 150),
        (612, 590, 4, (205, 240, 255), 160),
    ):
        x, y, s = x_dip * SCALE, y_dip * SCALE, size_dip * SCALE
        gd.line((x - s, y, x + s, y), fill=(*color, alpha), width=3)
        gd.line((x, y - s, x, y + s), fill=(*color, alpha), width=3)
        gd.ellipse((x - 6, y - 6, x + 6, y + 6), fill=(255, 253, 242, min(255, alpha + 25)))
    canvas = Image.alpha_composite(canvas, glints.filter(ImageFilter.GaussianBlur(4)))
    canvas = Image.alpha_composite(canvas, glints)
    return canvas


def add_frost_moon(canvas: Image.Image) -> Image.Image:
    """A restrained luminous moon behind Ganyu, with soft maria textures."""
    yy, xx = np.mgrid[0:HEIGHT, 0:WIDTH].astype(np.float32)
    dx = xx - MOON_X
    dy = yy - MOON_Y
    distance = np.sqrt(dx * dx + dy * dy)
    inside = np.clip((MOON_RADIUS - distance) / 3.0 + 0.5, 0.0, 1.0)

    # Very gentle lunar shading: brighter upper-left limb, muted pearl interior.
    light = np.clip(1.0 - (dx * 0.40 + dy * 0.72) / (MOON_RADIUS * 2.2), 0.0, 1.0)
    base_top = np.array([255, 237, 194], dtype=np.float32)
    base_bottom = np.array([205, 216, 208], dtype=np.float32)
    shade = np.repeat((0.5 + 0.5 * light)[:, :, None], 3, axis=2)
    rgb = base_bottom[None, None, :] * (1.0 - shade) + base_top[None, None, :] * shade
    # Subtle, low-contrast maria patterns give the disc a painted rather than flat look.
    maria = (
        np.sin(dx * 0.018 + 0.7) * np.cos(dy * 0.022 - 0.6)
        + 0.55 * np.sin(dx * 0.034 - dy * 0.016 + 1.3)
        + 0.35 * np.cos(dx * 0.043 + dy * 0.031)
    ) / 1.90
    rgb *= (1.0 + 0.046 * maria)[:, :, None]
    alpha = inside * (0.48 + 0.055 * (1.0 - distance / max(1.0, MOON_RADIUS)))
    moon = np.dstack([np.clip(rgb, 0, 255), np.clip(alpha * 255.0, 0, 255)]).astype(np.uint8)
    moon_img = Image.fromarray(moon, "RGBA")
    # Bloom makes the limb glow into the surrounding mist.
    glow = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(glow)
    draw.ellipse((MOON_X - MOON_RADIUS - 8, MOON_Y - MOON_RADIUS - 8,
                  MOON_X + MOON_RADIUS + 8, MOON_Y + MOON_RADIUS + 8),
                 fill=(255, 226, 165, 76))
    canvas = Image.alpha_composite(canvas, glow.filter(ImageFilter.GaussianBlur(45)))
    canvas = Image.alpha_composite(canvas, moon_img)
    return canvas


def add_celestial_rings(canvas: Image.Image) -> Image.Image:
    """Silver-ice and pale-gold Liyue astrolabe rings around the moon."""
    ornament = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(ornament)
    cx, cy = MOON_X, MOON_Y
    gold = (249, 221, 164)
    ice = (155, 225, 255)
    pearl = (225, 244, 255)

    for radius, color, alpha, width in (
        (210 * SCALE, gold, 52, 4),
        (244 * SCALE, ice, 104, 4),
        (275 * SCALE, ice, 50, 3),
        (303 * SCALE, gold, 36, 3),
    ):
        draw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius),
                     outline=(*color, alpha), width=width)

    # Broken arcs make the halo feel engraved rather than mechanical.
    for radius_dip, start, end, color, alpha, width in (
        (315, 194, 244, gold, 148, 7),
        (315, 250, 280, ice, 128, 5),
        (315, 14, 64, gold, 122, 6),
        (315, 104, 144, ice, 105, 5),
        (480, 198, 246, gold, 72, 4),
        (480, 300, 338, ice, 68, 4),
        (480, 72, 112, gold, 60, 3),
        (550, 191, 214, ice, 48, 3),
    ):
        radius = radius_dip * SCALE
        box = (cx - radius, cy - radius, cx + radius, cy + radius)
        draw.arc(box, start=start, end=end, fill=(*color, alpha), width=width)

    # Radial ticks along the main bezel, with longer marks every 30 degrees.
    for index in range(72):
        angle = math.radians(index * 5.0 - 90.0)
        outer = 250 * SCALE
        inner = (226 if index % 6 == 0 else 237) * SCALE
        draw.line((cx + math.cos(angle) * inner, cy + math.sin(angle) * inner,
                   cx + math.cos(angle) * outer, cy + math.sin(angle) * outer),
                  fill=(*ice, 112 if index % 6 == 0 else 46), width=3 if index % 6 == 0 else 2)

    # Four-point stars and small diamond nodes along the ornament.
    for angle_deg, radius_dip in ((-156, 244), (-122, 275), (-64, 244), (-38, 303),
                                  (-8, 244), (26, 244), (158, 244), (126, 275)):
        angle = math.radians(angle_deg)
        px = cx + math.cos(angle) * radius_dip * SCALE
        py = cy + math.sin(angle) * radius_dip * SCALE
        arm = 11 * SCALE
        color = gold if angle_deg % 2 == 0 else pearl
        draw.line((px - arm, py, px + arm, py), fill=(*color, 208), width=4)
        draw.line((px, py - arm, px, py + arm), fill=(*color, 208), width=4)
        draw.ellipse((px - 5, py - 5, px + 5, py + 5), fill=(255, 250, 230, 236))

    canvas = Image.alpha_composite(canvas, ornament.filter(ImageFilter.GaussianBlur(5)))
    canvas = Image.alpha_composite(canvas, ornament)
    return canvas


def draw_snowflake(layer: Image.Image, x: float, y: float, radius: float,
                   color: tuple[int, int, int], alpha: int, rotation: float = 0.0,
                   width: int = 3) -> None:
    draw = ImageDraw.Draw(layer)
    for arm in range(6):
        angle = rotation + arm * math.pi / 3.0
        ex = x + math.cos(angle) * radius
        ey = y + math.sin(angle) * radius
        draw.line((x, y, ex, ey), fill=(*color, alpha), width=width)
        # Two small side branches per arm give the classic frost-star silhouette.
        for side in (-1, 1):
            branch_angle = angle + side * math.radians(52)
            bx = x + math.cos(angle) * radius * 0.67
            by = y + math.sin(angle) * radius * 0.67
            draw.line((bx, by, bx + math.cos(branch_angle) * radius * 0.28,
                       by + math.sin(branch_angle) * radius * 0.28),
                      fill=(*color, int(alpha * 0.82)), width=max(1, width - 1))
    draw.ellipse((x - radius * 0.10, y - radius * 0.10, x + radius * 0.10, y + radius * 0.10),
                 fill=(255, 252, 238, min(255, alpha + 30)))


def add_frozen_bloom(canvas: Image.Image) -> Image.Image:
    """Sparse engraved snowflakes and rising ice shards around the stage."""
    far = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    for x_dip, y_dip, radius_dip, alpha, rot in (
        (164, 112, 18, 78, 0.12),
        (624, 86, 11, 68, 0.35),
        (694, 430, 13, 58, 0.05),
        (326, 392, 9, 66, 0.20),
        (608, 592, 14, 54, 0.28),
        (114, 480, 11, 46, 0.42),
    ):
        draw_snowflake(far, x_dip * SCALE, y_dip * SCALE, radius_dip * SCALE,
                       (175, 231, 255), alpha, rot, width=3)
    canvas = Image.alpha_composite(canvas, far.filter(ImageFilter.GaussianBlur(5)))
    canvas = Image.alpha_composite(canvas, far)

    shards = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(shards)
    for x_dip, y_dip, length_dip, width_dip, angle_deg, alpha in (
        (342, 344, 20, 6, -24, 130), (650, 312, 16, 5, 18, 115),
        (260, 566, 15, 5, 32, 95), (602, 628, 19, 6, -16, 100),
        (628, 506, 10, 4, 30, 120), (142, 292, 16, 5, -32, 86),
        (368, 84, 11, 4, 16, 115), (702, 570, 12, 4, -28, 78),
    ):
        cx, cy = x_dip * SCALE, y_dip * SCALE
        length, half = length_dip * SCALE, width_dip * SCALE * 0.5
        ang = math.radians(angle_deg)
        ca, sa = math.cos(ang), math.sin(ang)
        points = [
            (cx + ca * length, cy + sa * length),
            (cx - sa * half, cy + ca * half),
            (cx - ca * length, cy - sa * length),
            (cx + sa * half, cy - ca * half),
        ]
        draw.polygon(points, fill=(191, 235, 255, alpha), outline=(237, 251, 255, min(255, alpha + 55)))
        # Bright inner facet.
        draw.line((points[0], points[2]), fill=(255, 255, 250, min(255, alpha + 40)), width=2)
    shards = shards.filter(ImageFilter.GaussianBlur(0.7))
    halo = shards.filter(ImageFilter.GaussianBlur(9))
    canvas = Image.alpha_composite(canvas, halo)
    canvas = Image.alpha_composite(canvas, shards)
    return canvas


def add_mist_glints(canvas: Image.Image) -> Image.Image:
    """Cool horizontal sparkle beneath the figure, echoing a frozen lake."""
    glints = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(glints)
    for i in range(25):
        y = 1122 + i * 11.6
        spread = 190 + i * 18
        half = 58 + (i * 43 % 150)
        x = 500 + math.sin(i * 1.63) * spread
        color = (255, 227, 170) if i % 4 == 0 else (145, 230, 251)
        alpha = int(14 + 28 * (1.0 - i / 28.0))
        draw.ellipse((x - half, y - 2.1, x + half, y + 2.1), fill=(*color, alpha))
    glints = glints.filter(ImageFilter.GaussianBlur(3.0))
    return Image.alpha_composite(canvas, glints)


def composite_character(canvas: Image.Image) -> Image.Image:
    art = Image.open(ART).convert("RGBA")
    target_height = round(760 * SCALE)
    factor = target_height / art.height
    target_width = round(art.width * factor)
    art = art.resize((target_width, target_height), Image.Resampling.LANCZOS)

    # Clean the faint alpha dust in the far corners before deriving the rim light.
    alpha = art.getchannel("A").point(lambda value: 0 if value < 10 else value)
    alpha = Image.composite(alpha, Image.new("L", art.size, 0), alpha.point(lambda v: 255 if v else 0))
    art.putalpha(alpha)
    glow_alpha = alpha.filter(ImageFilter.GaussianBlur(25)).point(lambda value: int(value * 0.30))
    halo = Image.new("RGBA", art.size, (145, 225, 255, 0))
    halo.putalpha(glow_alpha)
    position = (-275 * SCALE, -8 * SCALE)
    canvas.alpha_composite(halo, dest=position)
    canvas.alpha_composite(art, dest=position)
    return canvas


def add_foreground_light(canvas: Image.Image) -> Image.Image:
    """Darken copy zones and ground the composition without hiding Ganyu."""
    rgba = np.asarray(canvas.convert("RGB"), dtype=np.float32) / 255.0
    yy = np.arange(HEIGHT, dtype=np.float32)[:, None] / HEIGHT
    xx = np.arange(WIDTH, dtype=np.float32)[None, :] / WIDTH

    # Top brand-bar shade.
    top = np.clip(1.0 - yy / 0.19, 0.0, 1.0) ** 1.6 * 0.64
    # Bottom grounding shade under the status strip, buttons and footer.
    bottom = np.clip((yy - 0.65) / 0.35, 0.0, 1.0) ** 1.28 * 0.87
    # Soft left copy shade, fading before the character's face.
    left = np.clip(1.0 - xx / 0.37, 0.0, 1.0) ** 1.45 * 0.44
    left = left * np.clip(1.0 - np.abs(yy - 0.34) / 0.58, 0.0, 1.0) ** 0.78
    # Subtle sky-blue vignette around the composition.
    dx = (xx - 0.43) / 0.70
    dy = (yy - 0.48) / 0.70
    vignette = np.clip(np.sqrt(dx * dx + dy * dy) - 0.49, 0.0, 1.0) * 0.48
    shade = np.clip(top + bottom + left + vignette, 0.0, 0.96)
    dark = np.array([1.5, 7.0, 18.0], dtype=np.float32)[None, None, :] / 255.0
    rgba = rgba * (1.0 - shade[:, :, None]) + dark * shade[:, :, None]
    output = Image.fromarray((np.clip(rgba, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8), "RGB")
    return output.convert("RGBA")


def main() -> None:
    if not ART.exists():
        raise SystemExit(f"Missing Ganyu artwork: {ART}")
    canvas = make_sky()
    canvas = add_starfield(canvas)
    canvas = add_frost_moon(canvas)
    canvas = add_celestial_rings(canvas)
    canvas = add_frozen_bloom(canvas)
    canvas = add_mist_glints(canvas)
    canvas = composite_character(canvas)
    canvas = add_foreground_light(canvas)

    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    PREVIEW.parent.mkdir(parents=True, exist_ok=True)
    result = canvas.convert("RGB")
    result.save(OUTPUT, format="PNG", optimize=True)
    result.resize((WIDTH // SCALE, HEIGHT // SCALE), Image.Resampling.LANCZOS).save(
        PREVIEW, format="PNG", optimize=True
    )
    print(f"Wrote {OUTPUT} ({OUTPUT.stat().st_size} bytes)")
    print(f"Wrote {PREVIEW} ({PREVIEW.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
