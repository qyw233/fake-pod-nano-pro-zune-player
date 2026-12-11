#!/usr/bin/env python3
"""Keep the SFO2 index and basic UI glyphs in flash for the TF-font build."""

import argparse
import struct
from pathlib import Path


def write_prefix(source, output):
    bank = source.read_bytes()
    magic, extra_count, page_count = struct.unpack_from("<4sII", bank)
    if magic != b"SFO2" or not page_count:
        raise ValueError("Expected an SFO2 outline bank")
    table_offset = 12 + 5 * 0x10000 + 9 * extra_count
    offsets = struct.unpack_from(f"<{page_count + 1}I", bank, table_offset)
    if offsets[0] != table_offset + 4 * (page_count + 1) or offsets[-1] != len(bank):
        raise ValueError("Invalid SFO2 page boundaries")

    # These are the non-ASCII glyphs used in fixed labels. Retaining a prefix
    # also covers basic Latin extensions and keeps every original file offset.
    end = offsets[0]
    for char in "·→":
        entry = 12 + 5 * ord(char)
        address = int.from_bytes(bank[entry:entry + 3], "little")
        if not 1 <= address <= page_count * 4096:
            raise ValueError(f"Missing UI glyph U+{ord(char):04X}")
        end = max(end, offsets[(address - 1) // 4096 + 1])
    output.write_bytes(bank[:end])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    write_prefix(args.source, args.output)
