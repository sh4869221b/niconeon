"""Regenerate the original Niconeon app icon from vector geometry.

Run from any directory: python tools/generate-app-icon.py (requires Pillow).
Outputs are committed so ordinary builds need only Go.
"""
from io import BytesIO
from pathlib import Path
import struct

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
SIZES = (16, 24, 32, 48, 64, 128, 256)


def artwork(size):
    # Supersample each output size independently, preserving the legacy
    # orange/white palette. Two trailing accents suggest scrolling comments.
    s = size * 4
    image = Image.new("RGBA", (s, s))
    draw = ImageDraw.Draw(image)

    def box(points):
        return tuple(round(i * s / 256) for i in points)

    draw.rounded_rectangle(box((12, 12, 243, 243)), radius=s * 9 // 40,
                           fill="#f56b16")
    draw.polygon([box(v) for v in ((66, 61), (66, 195), (156, 128))],
                 fill="#ffffff")
    for coords in ((154, 82, 205, 99), (162, 156, 205, 173)):
        draw.rounded_rectangle(box(coords), radius=max(1, s // 32),
                               fill="#fff0d6")
    return image.resize((size, size), Image.Resampling.LANCZOS)


def png(image):
    buf = BytesIO()
    image.save(buf, "PNG", optimize=True)
    return buf.getvalue()


def dib(image):
    size = image.width
    # Windows bitmap icons store bottom-up BGRA and a 1-bit AND mask.
    pixels = bytearray()
    mask = bytearray()
    for y in reversed(range(size)):
        row = bytearray(((size + 31) // 32) * 4)
        for x in range(size):
            r, g, b, a = image.getpixel((x, y))
            pixels.extend((b, g, r, a))
            if a == 0:
                row[x // 8] |= 128 >> (x % 8)
        mask.extend(row)
    return struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0,
                       0, 0, 0, 0) + pixels + mask


def resources(images):
    icons = [png(im) if im.width >= 128 else dib(im) for im in images]
    group = bytearray(struct.pack("<HHH", 0, 1, len(icons)))
    for index, (im, payload) in enumerate(zip(images, icons), 1):
        width = im.width % 256
        group.extend(struct.pack("<BBBBHHIH", width, width, 0, 0, 1, 32,
                                 len(payload), index))

    buf = bytearray()
    relocations = []

    def reserve(n):
        start = len(buf)
        buf.extend(bytes(n))
        return start

    def directory(entries):
        start = reserve(16 + 8 * len(entries))
        struct.pack_into("<H", buf, start + 14, len(entries))
        for index, (key, child) in enumerate(sorted(entries.items())):
            if isinstance(child, dict):
                pointer = directory(child) | 0x80000000
            else:
                pointer = reserve(16)
                relocations.append(pointer)
                struct.pack_into("<II", buf, pointer, len(buf), len(child))
                buf.extend(child)
                buf.extend(bytes(-len(buf) % 4))
            struct.pack_into("<II", buf, start + 16 + 8 * index, key, pointer)
        return start

    # Resource directories are type -> ID -> language -> payload.
    directory({3: {i: {0: data} for i, data in enumerate(icons, 1)},
               14: {1: {0: group}}})  # RT_ICON and RT_GROUP_ICON
    return buf, relocations


def coff(payload, relocations, machine, reloc_type):
    # A single .rsrc COFF section with image-relative RVA relocations.
    # The Go internal linker fixes each resource-data pointer at link time.
    relocs = b"".join(struct.pack("<IIH", p, 0, reloc_type) for p in relocations)
    symbol_table = struct.pack("<8sIhHBB", b".rsrc", 0, 1, 0, 3, 0)
    header = struct.pack("<HHIIIHH", machine, 1, 0,
                         60 + len(payload) + len(relocs), 1, 0, 0)
    section = struct.pack("<8sIIIIIIHHI", b".rsrc", 0, 0, len(payload), 60,
                          60 + len(payload), 0, len(relocations), 0,
                          0x40300040)
    return header + section + payload + relocs + symbol_table + struct.pack("<I", 4)


def main():
    images = [artwork(size) for size in SIZES]
    (ROOT / "assets").mkdir(exist_ok=True)
    (ROOT / "assets" / "app-icon.png").write_bytes(png(images[-2]))
    payload, relocations = resources(images)
    (ROOT / "app_icon_windows_amd64.syso").write_bytes(
        coff(payload, relocations, 0x8664, 0x0003))
    (ROOT / "app_icon_windows_arm64.syso").write_bytes(
        coff(payload, relocations, 0xAA64, 0x0002))


if __name__ == "__main__":
    main()
