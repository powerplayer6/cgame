"""Convert a JPG / PNG image into the game's .tex format.

Needs Pillow:  pip install pillow

.tex layout (little-endian):
    bytes 0-3    magic "TEX1"
    bytes 4-5    width
    bytes 6-7    height
    bytes 8-9    format (0 = 16-bit 565, same bit order as the PSP's GU_PSM_5650)
    bytes 10-15  reserved, zero
    bytes 16+    width * height pixels, row by row, top row first
"""
import struct
from pathlib import Path

from PIL import Image, ImageOps

SIZE = 64  # output width and height: a power of two, up to 512
HERE = Path(__file__).resolve().parent
OUT_DIR = HERE / "assets" / "textures"


def convert(source: Path) -> Path:
    with Image.open(source) as original:
        image = ImageOps.exif_transpose(original).convert("RGBA")  # respect phone rotation

    # Put transparent areas on white, since 565 has no alpha
    white = Image.new("RGBA", image.size, (255, 255, 255, 255))
    image = Image.alpha_composite(white, image).convert("RGB")

    # Center-crop to a square and resize
    image = ImageOps.fit(image, (SIZE, SIZE), Image.LANCZOS)

    data = bytearray(struct.pack("<4sHHH6x", b"TEX1", SIZE, SIZE, 0))
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b = image.getpixel((x, y))
            # PSP order: red in the low bits, blue in the high bits
            data += struct.pack("<H", (r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11))

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    target = OUT_DIR / (source.stem + ".tex")
    target.write_bytes(data)
    return target


def main():
    name = input("Image file name (e.g. face.jpeg): ").strip().strip('"')
    source = HERE / name  # a full path also works

    if not source.is_file():
        print(f"Not found: {source}")
    elif source.suffix.lower() not in (".jpg", ".jpeg", ".png"):
        print("Please use a .jpg, .jpeg or .png file.")
    else:
        try:
            target = convert(source)
            print(f"Saved {target} ({target.stat().st_size} bytes)")
        except OSError as error:
            print(f"Could not convert: {error}")


if __name__ == "__main__":
    main()
    input("Press Enter to close...")