#!/usr/bin/env python3
"""Pack Traditional and Simplified GNU Unifont glyphs for the 128x64 XH-S3E OLED.

Offline: uses only the pinned SDK's generated LVGL font and Python 3's
Big5 mapping. Keep all 5401 primary ideographs (A440–C67E), plus a
secondary block subset (C940–F9D5), prioritizing characters also in GB2312
before taking the remainder in Big5 order. Symbols not in the SDK's font
are original pixel primitives. Also include all 6,763 GB2312 ideographs,
without removing any v4 glyphs. Keep the data below 385 KiB.
"""
import argparse
from pathlib import Path
import re
import zlib

ROOT = Path(__file__).resolve().parents[1]
FONT = ROOT / "components/muse/fonts/muse_font_cjk_16.c"
OUTPUT = ROOT / "main/xh_dash_font.inc"
PUNCTUATION = "　、。〈〉《》「」『』【】！，：；？～％（）［］｛｝／"
SYMBOLS = "…—–×℃°→←↑↓±✓✔✗★☆●○•"


def big5_ideographs(start, stop):
    for code in range(start, stop + 1):
        try:
            ch = code.to_bytes(2, "big").decode("big5")
        except UnicodeDecodeError:
            continue
        if len(ch) == 1 and "\u4e00" <= ch <= "\u9fff":
            yield ord(ch)


def shared_gb2312(code):
    try:
        chr(code).encode("gb2312")
        return True
    except UnicodeEncodeError:
        return False


def select_codes():
    primary = set(big5_ideographs(0xA440, 0xC67E))
    if len(primary) != 5401:
        raise ValueError("Unexpected Big5 primary repertoire")
    secondary = [code for code in dict.fromkeys(big5_ideographs(0xC940, 0xF9D5))
                 if code not in primary]
    secondary.sort(key=lambda code: not shared_gb2312(code))
    simplified = {code for code in range(0x4e00, 0xa000) if shared_gb2312(code)}
    if len(simplified) != 6763:
        raise ValueError("Unexpected GB2312 ideograph repertoire")
    return sorted(primary | set(secondary[:3060]) | simplified | set(map(ord, PUNCTUATION + SYMBOLS)))


def symbol_bitmap(ch):
    from math import cos, sin, pi
    bits = bytearray(32)

    def point(x, y):
        if 0 <= x < 16 and 0 <= y < 16:
            bits[2*y + x//8] |= 0x80 >> (x % 8)

    def line(x0, y0, x1, y1):
        n = max(abs(x1 - x0), abs(y1 - y0), 1)
        for i in range(n + 1):
            point(round(x0 + (x1-x0)*i/n), round(y0 + (y1-y0)*i/n))

    def path(*points):
        for a, b in zip(points, points[1:]):
            line(*a, *b)

    def disc(cx, cy, r, fill=True):
        for y in range(cy-r, cy+r+1):
            for x in range(cx-r, cx+r+1):
                d = (x-cx)**2 + (y-cy)**2
                if d <= r*r and (fill or d >= (r-1)**2):
                    point(x, y)

    if ch in "—–":
        line(1 if ch == "—" else 4, 8, 14 if ch == "—" else 11, 8)
    elif ch == "…":
        for x in (3, 7, 11): disc(x, 12, 1)
    elif ch in "×✗":
        line(4, 4, 11, 11)
        line(11, 4, 4, 11)
        if ch == "✗":
            line(3, 4, 10, 11)
            line(12, 4, 5, 11)
    elif ch in "℃°":
        disc(3 if ch == "℃" else 7, 4, 2, False)
        if ch == "℃":
            path((13, 4), (11, 3), (8, 4), (7, 6), (7, 11), (9, 13), (12, 13), (14, 12))
    elif ch in "→←↑↓":
        points = [(2, 8, 13, 8), (9, 4, 13, 8), (9, 12, 13, 8)]
        def rotate(x, y):
            return {"→": (x, y), "←": (15-x, y), "↑": (y, 15-x), "↓": (y, x)}[ch]
        for x0, y0, x1, y1 in points:
            line(*rotate(x0, y0), *rotate(x1, y1))
    elif ch == "±":
        line(4, 6, 11, 6)
        line(7, 2, 7, 10)
        line(4, 13, 11, 13)
    elif ch in "✓✔":
        path((2, 8), (6, 12), (13, 3))
        if ch == "✔":
            path((2, 9), (6, 13), (13, 4))
    elif ch in "★☆":
        coords = [(round(7.5 + r*cos(i*pi/5-pi/2)), round(7.5 + r*sin(i*pi/5-pi/2)))
                  for i, r in enumerate([7, 3]*5)]
        path(*(coords + coords[:1]))
        if ch == "★":
            for y in range(16):
                hits = sorted(ax+(y-ay)*(bx-ax)/(by-ay)
                              for (ax,ay),(bx,by) in zip(coords, coords[1:]+coords[:1])
                              if min(ay,by) <= y < max(ay,by))
                for lo, hi in zip(hits[::2], hits[1::2]):
                    line(round(lo), y, round(hi), y)
    elif ch in "●○•":
        disc(7, 8, 2 if ch == "•" else 5, ch != "○")
    else:
        raise ValueError(f"No rasterizer for {ch!r}")
    return bits


def source_glyphs():
    source = FONT.read_text(encoding="utf-8")
    notice = (source.split("*/", 1)[0] + "*/").replace(
        "an unaltered subset\n * converted for LVGL by tools/muse/gen_cjk_font.sh.",
        "derived from the LVGL\n * subset in components/muse/fonts/muse_font_cjk_16.c.",
    )
    bitmap = source.split("uint8_t glyph_bitmap[] = {", 1)[1].split("};", 1)[0]
    desc = source.split("lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {", 1)[1].split("};", 1)[0]
    codes = [int(v, 16) for v in re.findall(r"/\* U\+([0-9A-F]+) ", bitmap)]
    bitmap = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]+)\b", re.sub(r"/\*.*?\*/", "", bitmap, flags=re.S)))
    rows = [tuple(map(int, vals)) for vals in re.findall(
        r"\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)",
        desc,
    )][1:]  # LVGL reserves glyph ID 0.
    if len(rows) != len(codes) or len(set(codes)) != len(codes):
        raise ValueError("Unexpected LVGL glyph indexes")
    return notice, bitmap, dict(zip(codes, rows))


def cell(bitmap, desc):
    index, _, width, height, ofs_x, ofs_y = desc
    # LVGL packs cropped glyphs without padding each row. The 16 px
    # cell baseline is y=14. Very few glyphs have a 17-pixel bounding
    # box: compress that axis conservatively, merging rather than
    # discarding a row/column of strokes. Otherwise preserve all pixels.
    dw, dh = min(width, 16), min(height, 16)
    x0 = max(0, min(16 - dw, ofs_x))
    y0 = max(0, min(16 - dh, 14 - height - ofs_y))
    packed = bytearray(32)
    for i in range(width * height):
        if bitmap[index + i // 8] & (0x80 >> (i % 8)):
            y, x = divmod(i, width)
            if width == 17 and x == 16:
                x -= 1
            if height == 17 and y == 16:
                y -= 1
            # Scale larger unexpected boxes as well (not present in Unifont).
            x = x * dw // width if width > 17 else x
            y = y * dh // height if height > 17 else y
            x += x0
            y += y0
            packed[y * 2 + x // 8] |= 0x80 >> (x % 8)
    return packed


def generate():
    codes = select_codes()
    notice, bitmap, descriptors = source_glyphs()
    glyphs = [bytes(symbol_bitmap(chr(cp)) if chr(cp) in SYMBOLS else cell(bitmap, descriptors[cp]))
              for cp in codes]
    for cp, bits in zip(codes, glyphs):
        if cp != 0x3000 and not any(bits):
            raise ValueError(f"Blank glyph U+{cp:04X}")
    block_size = 256
    blocks = [zlib.compress(b"".join(glyphs[i:i+block_size]), 9)
              for i in range(0,len(glyphs),block_size)]
    offsets = [0]
    for block in blocks:
        offsets.append(offsets[-1] + len(block))
    packed = b"".join(blocks)
    size = 2 * len(codes) + 4 * len(offsets) + len(packed)
    if size >= 385 * 1024:
        raise ValueError(f"Font budget exceeded: {size}")
    result = [
        notice,
        "/* Generated by tools/gen_xh_dashboard_font.py from the bundled Unifont.",
        " * Font copyright/license: components/muse/fonts/LICENSE-unifont.txt.",
        " * Basic non-CJK symbols were drawn as pixel primitives in the generator.",
        f" * XH-S3E dashboard subset: {len(codes)} cells, {size} data bytes.",
        " * 16 rows per glyph; each row is two bytes, leftmost pixel in bit 7.",
        " */",
        "#include <stdint.h>",
        f"#define XH_CJK_BLOCK_GLYPHS {block_size}",
        "",
        "static const uint16_t xh_cjk_codes[] = {",
    ]
    for i in range(0, len(codes), 12):
        result.append("    " + ", ".join(f"0x{code:04x}" for code in codes[i:i+12]) + ",")
    result += ["};", "", "static const uint32_t xh_cjk_offsets[] = {"]
    for i in range(0, len(offsets), 8):
        result.append("    " + ", ".join(map(str, offsets[i:i+8])) + ",")
    result += ["};", "", "static const uint8_t xh_cjk_pack[] = {"]
    for i in range(0, len(packed), 16):
        result.append("    " + ", ".join(f"0x{byte:02x}" for byte in packed[i:i+16]) + ",")
    result.extend(["};", ""])
    return "\n".join(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=OUTPUT)
    out = parser.parse_args().output
    out.write_text(generate(), encoding="utf-8")
