"""Build the Ganyu-themed multi-resolution Windows icon from official art.

The transparent illustration is the official Genshin Impact gacha key visual,
mirrored by the public Enka.Network asset library:
https://enka.network/ui/UI_Gacha_AvatarImg_Ganyu.png
The extracted source lives at assets/ganyu_official.png.
"""

from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "assets" / "ganyu_official.png"
OUTPUT = ROOT / "src" / "FrameUnlocker" / "app.ico"
PNG_OUTPUT = ROOT / "src" / "FrameUnlocker" / "app_icon.png"
PREVIEW = ROOT / "build" / "app-icon-preview.png"
SIZE = 1024

# Tight, face-forward crop from the 2048 x 1024 transparent illustration.
# It keeps the red-black qilin horns, ice-blue hair, amber eyes and gold trim,
# which remain distinguishable even at a 16 px taskbar size.
CROP = (902, 140, 1142, 380)


def make_background() -> Image.Image:
    """Midnight-teal tile with a frosted moon halo and champagne rim light."""
    yy, xx = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
    u = xx / (SIZE - 1)
    v = yy / (SIZE - 1)

    # Deep mountain-night gradient: blue-teal top to near-black indigo bottom.
    t = np.clip(0.38 * u + 0.62 * v, 0.0, 1.0)[:, :, None]
    top = np.array([17, 48, 82], dtype=np.float32) / 255.0
    bottom = np.array([3, 13, 30], dtype=np.float32) / 255.0
    rgb = top * (1.0 - t) + bottom * t

    def add_glow(cx: float, cy: float, radius: float, color: tuple[int, int, int],
                 strength: float) -> None:
        nonlocal rgb
        dx = (xx - cx) / radius
        dy = (yy - cy) / radius
        falloff = np.exp(-(dx * dx + dy * dy) * 2.4).astype(np.float32)
        col = np.asarray(color, dtype=np.float32)[None, None, :] / 255.0
        rgb += falloff[:, :, None] * col * strength

    add_glow(664, 286, 390, (255, 222, 157), 0.67)   # frost-moon / champagne light
    add_glow(182, 698, 470, (52, 185, 224), 0.43)    # glacial cyan
    add_glow(404, 898, 490, (48, 91, 166), 0.25)     # deep snow-indigo
    add_glow(864, 712, 360, (131, 217, 247), 0.14)   # soft ice rim

    # Painted lunar disc behind the portrait; low contrast so Ganyu stays readable.
    cx, cy, radius = 575.0, 438.0, 362.0
    dist = np.sqrt((xx - cx) ** 2 + (yy - cy) ** 2)
    inside = np.clip((radius - dist) / 4.0 + 0.5, 0.0, 1.0)
    moon_col = np.array([228, 219, 183], dtype=np.float32)[None, None, :]
    moon_alpha = inside * 0.15
    rgb = rgb * (1.0 - moon_alpha[:, :, None]) + (moon_col / 255.0) * moon_alpha[:, :, None]

    rng = np.random.default_rng(1129)
    rgb += rng.normal(0.0, 0.58 / 255.0, (SIZE, SIZE, 1)).astype(np.float32)
    pixels = (np.clip(rgb, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    return Image.fromarray(pixels, "RGB").convert("RGBA")


def draw_snowflake(draw: ImageDraw.ImageDraw, cx: float, cy: float, radius: float,
                   color: tuple[int, int, int], alpha: int, width: int = 3) -> None:
    for arm in range(6):
        angle = arm * math.pi / 3.0 + math.pi / 6.0
        end_x = cx + math.cos(angle) * radius
        end_y = cy + math.sin(angle) * radius
        draw.line((cx, cy, end_x, end_y), fill=(*color, alpha), width=width)
        for side in (-1, 1):
            branch = angle + side * math.radians(50)
            bx = cx + math.cos(angle) * radius * 0.64
            by = cy + math.sin(angle) * radius * 0.64
            draw.line((bx, by, bx + math.cos(branch) * radius * 0.30,
                       by + math.sin(branch) * radius * 0.30),
                      fill=(*color, int(alpha * 0.84)), width=max(1, width - 1))


def build_master() -> Image.Image:
    if not ART.exists():
        raise SystemExit(f"Missing Ganyu artwork: {ART}")
    canvas = make_background()

    # Engraved Liyue frost jewels behind the portrait.
    ornament = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(ornament)
    for inset, alpha, width in ((46, 110, 5), (72, 58, 3)):
        draw.ellipse((inset, inset, SIZE - inset, SIZE - inset),
                     outline=(170, 231, 255, alpha), width=width)
    for inset, alpha, width in ((20, 92, 4), (92, 34, 3)):
        draw.ellipse((inset, inset, SIZE - inset, SIZE - inset),
                     outline=(250, 222, 162, alpha), width=width)
    draw.arc((-14, 156, SIZE + 16, SIZE + 228), start=206, end=322,
             fill=(250, 224, 168, 120), width=6)
    draw.arc((60, 38, SIZE - 38, SIZE - 60), start=196, end=246,
             fill=(164, 232, 255, 110), width=5)

    # Glints and delicate six-armed snow crystals kept inside the rounded tile.
    for x, y in ((158, 188), (874, 238), (180, 826), (852, 850), (768, 128)):
        arm = 13
        draw.line((x - arm, y, x + arm, y), fill=(255, 238, 187, 192), width=3)
        draw.line((x, y - arm, x, y + arm), fill=(255, 238, 187, 192), width=3)
        draw.ellipse((x - 4, y - 4, x + 4, y + 4), fill=(255, 250, 230, 238))
    draw_snowflake(draw, 126, 388, 46, (179, 234, 255), 120, width=4)
    draw_snowflake(draw, 900, 590, 36, (193, 238, 255), 108, width=3)
    draw_snowflake(draw, 260, 120, 24, (207, 242, 255), 98, width=3)
    canvas = Image.alpha_composite(canvas, ornament.filter(ImageFilter.GaussianBlur(6)))
    canvas = Image.alpha_composite(canvas, ornament)

    art = Image.open(ART).convert("RGBA").crop(CROP)
    art = art.resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    # Remove nearly invisible matte residue so the rim glow stays clean.
    alpha = art.getchannel("A").point(lambda value: 0 if value < 8 else value)
    art.putalpha(alpha)

    # Fine frost light lifts blue hair and red horns from the midnight tile.
    glow_alpha = alpha.filter(ImageFilter.GaussianBlur(15)).point(
        lambda value: int(value * 0.27)
    )
    edge_glow = Image.new("RGBA", (SIZE, SIZE), (146, 226, 255, 0))
    edge_glow.putalpha(glow_alpha)
    canvas = Image.alpha_composite(canvas, edge_glow)
    canvas = Image.alpha_composite(canvas, art)

    # Slight bottom grounding shade keeps the small icon from looking cut out.
    shade = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shade)
    for y in range(706, SIZE):
        a = int(86 * ((y - 706) / (SIZE - 706)) ** 1.35)
        sd.line((0, y, SIZE, y), fill=(2, 11, 29, a))
    canvas = Image.alpha_composite(canvas, shade)

    # Rounded tile silhouette.
    rounded = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(rounded).rounded_rectangle(
        (10, 10, SIZE - 11, SIZE - 11), radius=218, fill=255
    )
    canvas.putalpha(rounded)

    # Champagne gold -> glacier-blue bevel; both are signature Ganyu accents.
    ring_outer = Image.new("L", (SIZE, SIZE), 0)
    ring_inner = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(ring_outer).rounded_rectangle(
        (16, 16, SIZE - 17, SIZE - 17), radius=212, fill=255
    )
    ImageDraw.Draw(ring_inner).rounded_rectangle(
        (39, 39, SIZE - 40, SIZE - 40), radius=190, fill=255
    )
    ring_mask = ImageChops.subtract(ring_outer, ring_inner)
    ring_rgb = np.zeros((SIZE, SIZE, 3), dtype=np.float32)
    gx = np.linspace(0.0, 1.0, SIZE, dtype=np.float32)[None, :]
    gy = np.linspace(0.0, 1.0, SIZE, dtype=np.float32)[:, None]
    path_t = np.clip(0.50 * gx + 0.50 * gy, 0.0, 1.0)
    c0 = np.array([255, 235, 181], dtype=np.float32)
    c1 = np.array([132, 219, 250], dtype=np.float32)
    for channel in range(3):
        ring_rgb[:, :, channel] = c0[channel] + (c1[channel] - c0[channel]) * path_t
    border = Image.fromarray(np.clip(ring_rgb, 0, 255).astype(np.uint8), "RGB").convert("RGBA")
    border.putalpha(ring_mask)
    canvas = Image.alpha_composite(canvas, border)

    # Ultra-fine inner pearl highlight.
    highlight = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    ImageDraw.Draw(highlight).rounded_rectangle(
        (46, 46, SIZE - 47, SIZE - 47), radius=184,
        outline=(240, 251, 255, 76), width=4
    )
    canvas = Image.alpha_composite(canvas, highlight)
    return canvas


def main() -> None:
    master = build_master()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    PREVIEW.parent.mkdir(parents=True, exist_ok=True)
    sizes = [(256, 256), (128, 128), (64, 64), (48, 48), (40, 40),
             (32, 32), (24, 24), (20, 20), (16, 16)]
    master.save(OUTPUT, format="ICO", sizes=sizes)
    master.resize((256, 256), Image.Resampling.LANCZOS).save(PNG_OUTPUT, format="PNG", optimize=True)
    master.resize((512, 512), Image.Resampling.LANCZOS).save(PREVIEW, format="PNG", optimize=True)
    print(f"Wrote {OUTPUT} ({OUTPUT.stat().st_size} bytes)")
    print(f"Wrote {PNG_OUTPUT} ({PNG_OUTPUT.stat().st_size} bytes)")
    print(f"Wrote {PREVIEW} ({PREVIEW.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
