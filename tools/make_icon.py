"""Generate the FrameUnlock application icon without external art assets."""

from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "src" / "FrameUnlocker" / "app.ico"
SIZE = 1024


def lerp(a: int, b: int, t: float) -> int:
    return round(a + (b - a) * t)


def make_master() -> Image.Image:
    # Diagonal cyan -> azure gradient inside a softly rounded square.
    top_left = (104, 239, 222)
    bottom_right = (72, 126, 244)
    pixels = []
    for y in range(SIZE):
        for x in range(SIZE):
            t = min(1.0, max(0.0, (x * 0.48 + y * 0.52) / SIZE))
            pixels.append(tuple(lerp(top_left[i], bottom_right[i], t) for i in range(3)))
    gradient = Image.new("RGB", (SIZE, SIZE))
    gradient.putdata(pixels)
    image = gradient.convert("RGBA")

    # Soft window-light highlight on the upper-left corner.
    highlight = Image.new("L", (SIZE, SIZE), 0)
    hd = ImageDraw.Draw(highlight)
    hd.ellipse((-220, -330, 620, 510), fill=82)
    highlight = highlight.filter(ImageFilter.GaussianBlur(120))
    white = Image.new("RGBA", (SIZE, SIZE), (255, 255, 255, 0))
    white.putalpha(highlight)
    image = Image.alpha_composite(image, white)

    mask = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(mask).rounded_rectangle((32, 32, SIZE - 32, SIZE - 32), radius=224, fill=255)
    image.putalpha(mask)

    # Subtle edge highlight.
    edge = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    ImageDraw.Draw(edge).rounded_rectangle(
        (46, 46, SIZE - 46, SIZE - 46),
        radius=212,
        outline=(255, 255, 255, 54),
        width=9,
    )
    image = Image.alpha_composite(image, edge)

    points = [(622, 118), (248, 574), (468, 574), (370, 910), (780, 398), (552, 398)]
    shadow = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).polygon([(x + 12, y + 18) for x, y in points], fill=(6, 34, 74, 110))
    shadow = shadow.filter(ImageFilter.GaussianBlur(17))
    image = Image.alpha_composite(image, shadow)

    bolt = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    ImageDraw.Draw(bolt).polygon(points, fill=(247, 255, 255, 255))
    image = Image.alpha_composite(image, bolt)
    return image


def main() -> None:
    master = make_master()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    sizes = [(256, 256), (128, 128), (64, 64), (48, 48), (40, 40), (32, 32), (24, 24), (20, 20), (16, 16)]
    master.save(OUTPUT, format="ICO", sizes=sizes)
    print(f"Wrote {OUTPUT} ({OUTPUT.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
