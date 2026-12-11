#!/usr/bin/env python3
"""Pack every mapped glyph in the Noto faces into SGL's flash outline font."""

import argparse
import struct
import zlib
from pathlib import Path

from fontTools.pens.basePen import BasePen
from fontTools.ttLib import TTFont

UNITS_PER_EM = 192
BMP_SIZE = 0x10000
PAGE_SIZE = 4096


def zigzag(value):
    return 2 * value if value >= 0 else -2 * value - 1


def emit_varint(data, value):
    while value >= 0x80:
        data.append((value & 0x7f) | 0x80)
        value >>= 7
    data.append(value)


class OutlinePen(BasePen):
    def __init__(self, glyphs, units):
        super().__init__(glyphs)
        self.scale = UNITS_PER_EM / units
        self.data = bytearray()
        self.position = (0, 0)
        self.vertices = 0

    def command(self, opcode, *points):
        x, y = self.position
        values = []
        for point in points:
            nx, ny = (round(component * self.scale) for component in point)
            values.extend((nx - x, ny - y))
            x, y = nx, ny
        self.position = (x, y)
        if opcode == 3:
            if values[1] == 0:
                opcode, values = 1, values[:1]
            elif values[0] == 0:
                opcode, values = 2, values[1:]
        first, *rest = [zigzag(delta) for delta in values]
        self.data.append((opcode << 5) | min(first, 31))
        if first >= 31:
            emit_varint(self.data, first - 31)
        for value in rest:
            emit_varint(self.data, value)
        self.vertices += 1

    def _moveTo(self, point):
        self.command(0, point)

    def _lineTo(self, point):
        self.command(3, point)

    def _qCurveToOne(self, control, point):
        self.command(4, control, point)

    def _curveToOne(self, control1, control2, point):
        self.command(5, control1, control2, point)

    def _closePath(self):
        pass

    def _endPath(self):
        pass


def collect(paths):
    glyphs = {}
    max_vertices = 0
    for path in paths:
        with TTFont(path) as source:
            units = source["head"].unitsPerEm
            glyph_set = source.getGlyphSet()
            raster_records = {}
            added = 0
            for codepoint, name in sorted(source.getBestCmap().items()):
                if codepoint in glyphs or name == ".notdef":
                    continue
                if name not in raster_records:
                    glyph = glyph_set[name]
                    pen = OutlinePen(glyph_set, units)
                    glyph.draw(pen)
                    max_vertices = max(max_vertices, pen.vertices)
                    advance = round(glyph.width * UNITS_PER_EM / units)
                    header = struct.pack("<HH", advance, pen.vertices)
                    raster_records[name] = header + pen.data
                glyphs[codepoint] = raster_records[name]
                added += 1
            print(f"{path.name}: {added:,} mapped codepoints", flush=True)
    return glyphs, max_vertices


def write_bank(path, glyphs):
    supplementary = sum(cp >= BMP_SIZE for cp in glyphs)
    index = bytearray(5 * BMP_SIZE)
    extra = bytearray()
    page = bytearray()
    pages = []
    offsets = {}

    def finish_page():
        raw = bytes(page).ljust(PAGE_SIZE, b"\x00")
        compressed = zlib.compress(raw, level=9, wbits=-15)
        pages.append(compressed if len(compressed) < PAGE_SIZE else raw)
        page.clear()

    for cp, outline in sorted(glyphs.items()):
        # Keep metrics in the index, so measuring a line never inflates a page.
        advance, data = outline[:2], outline[2:]
        if data not in offsets:
            if len(data) > PAGE_SIZE:
                raise ValueError(f"U+{cp:04X} outline is larger than a page")
            if len(page) + len(data) > PAGE_SIZE:
                finish_page()
            offsets[data] = len(pages) * PAGE_SIZE + len(page) + 1
            page.extend(data)
        entry = offsets[data].to_bytes(3, "little") + advance
        if cp < BMP_SIZE:
            index[5 * cp:5 * cp + 5] = entry
        else:
            extra.extend(cp.to_bytes(4, "little") + entry)
    if page:
        finish_page()

    start = 12 + len(index) + len(extra) + 4 * (len(pages) + 1)
    boundaries = bytearray(struct.pack("<I", start))
    for block in pages:
        start += len(block)
        boundaries.extend(struct.pack("<I", start))
    header = struct.pack("<4sII", b"SFO2", supplementary, len(pages))
    path.write_bytes(header + index + extra + boundaries + b"".join(pages))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("fonts", nargs="+", type=Path, help="Noto faces in source preference order")
    args = parser.parse_args()
    glyphs, max_vertices = collect(args.fonts)
    write_bank(args.output, glyphs)
    print(f"{len(glyphs):,} codepoints, {max_vertices} max vertices, {args.output.stat().st_size:,} bytes")


if __name__ == "__main__":
    main()
