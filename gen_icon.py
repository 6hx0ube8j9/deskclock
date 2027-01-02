import math
import struct
import zlib
from pathlib import Path

SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
R, G, B = 14, 138, 125  # #0E8A7D Fluent 青绿


def dist_seg(px: float, py: float, x1: float, y1: float, x2: float, y2: float) -> float:
    dx, dy = x2 - x1, y2 - y1
    len2 = dx * dx + dy * dy
    t = ((px - x1) * dx + (py - y1) * dy) / len2 if len2 > 0.0 else 0.0
    t = max(0.0, min(1.0, t))
    return math.hypot(px - (x1 + t * dx), py - (y1 + t * dy))


def alpha_at(x: int, y: int, size: int) -> int:
    c = (size - 1) * 0.5
    radius = size * 0.42
    stroke = max(1.2, size * 0.09)
    dr = abs(math.hypot(x - c, y - c) - radius)
    d1 = dist_seg(x, y, c, c, c, c - radius * 0.56)
    d2 = dist_seg(x, y, c, c, c + radius * 0.44, c + radius * 0.14)
    cov = max(0.0, min(1.0, 1.0 - (min(dr, d1, d2) - stroke * 0.45)))
    return int(cov * 255.0 + 0.5)


def make_dib(size: int) -> bytes:
    hdr = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    xor_buf = bytearray()
    stride = ((size + 31) // 32) * 4
    and_buf = bytearray(stride * size)
    for row, y in enumerate(range(size - 1, -1, -1)):
        base = row * stride
        for x in range(size):
            a = alpha_at(x, y, size)
            if a:
                xor_buf += bytes((B, G, R, a))
            else:
                xor_buf += b"\x00\x00\x00\x00"
                and_buf[base + (x >> 3)] |= 1 << (7 - (x & 7))
    return hdr + bytes(xor_buf) + bytes(and_buf)


def png_chunk(kind: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(kind + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)


def make_png(size: int) -> bytes:
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        for x in range(size):
            a = alpha_at(x, y, size)
            raw += bytes((R, G, B, a)) if a else b"\x00\x00\x00\x00"
    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", ihdr)
        + png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + png_chunk(b"IEND", b"")
    )


def main() -> None:
    blobs = [make_png(s) if s == 256 else make_dib(s) for s in SIZES]
    out = bytearray(struct.pack("<HHH", 0, 1, len(SIZES)))
    offset = 6 + 16 * len(SIZES)
    for s, blob in zip(SIZES, blobs):
        wh = 0 if s == 256 else s
        out += struct.pack("<BBBBHHII", wh, wh, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    for blob in blobs:
        out += blob
    target = Path(__file__).resolve().parent / "deskclock.ico"
    target.write_bytes(out)


if __name__ == "__main__":
    main()
