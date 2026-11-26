"""PNG files for the tools' previews, written without a library: 8 bits a channel, each row with filter 0 (none)."""

import struct
import zlib

GREY = 0
RGB = 2


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


# rows: one bytes object per row, a byte a pixel (GREY) or three (RGB).
def encode(width, height, rows, colour_type=GREY):
    header = struct.pack(">IIBBBBB", width, height, 8, colour_type, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9))
            + chunk(b"IEND", b""))
