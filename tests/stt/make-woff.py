"""Wrap a local SFNT in WOFF 1 with out-of-order tables and optional blocks."""
from pathlib import Path
import struct
import sys
import zlib


def wrap(data):
    count = struct.unpack_from(">H", data, 4)[0]
    directory = bytearray(count * 20)
    body = bytearray()
    total = 12 + count * 16
    start = 44 + len(directory)
    for i in reversed(range(count)):
        tag, check, offset, length = struct.unpack_from(">4sIII", data, 12 + 16*i)
        raw = data[offset:offset+length]
        packed = zlib.compress(raw)
        if len(packed) >= length:
            packed = raw
        struct.pack_into(">4s4I", directory, 20*i, tag, start+len(body),
                         len(packed), length, check)
        body += packed
        body += bytes(-len(body) % 4)
        total += (length+3) & ~3
    meta = b'<metadata version="1.0"></metadata>'
    compressed = zlib.compress(meta)
    meta_offset = start + len(body)
    body += compressed
    body += bytes(-len(body) % 4)
    private = b"private"
    private_offset = start + len(body)
    body += private
    header = struct.pack(">4s4sIHHIHH5I", b"wOFF", data[:4], start+len(body),
                         count, 0, total, 1, 0, meta_offset, len(compressed),
                         len(meta), private_offset, len(private))
    return header + directory + body


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(wrap(Path(sys.argv[1]).read_bytes()))
