"""Tiny portable WOFF 2 fixtures. Emit a single stored Brotli meta-block."""
from pathlib import Path
import runpy
import struct
import sys

root = Path(__file__).resolve().parents[1]
writer = runpy.run_path(str(root / "issue-1441/make-fonts.py"))
read = runpy.run_path(str(root / "varc/make-hvvar-fonts.py"))["read_tables"]


def base128(n):
    result = [n & 127]
    while n >= 128:
        n >>= 7
        result.append(128 | (n & 127))
    return bytes(reversed(result))


def wrap(sfnt, transform=False, collection=False, metrics=False):
    tables = read(sfnt)
    replacements = {}
    count = int.from_bytes(tables[b"maxp"][4:6], "big")
    if transform:
        # A rectangle per glyph. Encode axis-aligned deltas and no instructions.
        streams = [b"\0\1"*count, b"\4"*count, bytes([1, 5, 13, 4])*count,
                   bytes([0, 188, 244, 188, 0])*count, b"", bytes(4), b""]
        replacements[b"glyf"] = struct.pack(">4H7I", 0, 0, count, 1, *map(len, streams)) + b"".join(streams)
        tables[b"glyf"] = bytes(24*count)
        replacements[b"loca"] = b""
    if transform or metrics:
        replacements[b"hmtx"] = b"\3" + struct.pack(">H", 600)*count
    entries = list(tables.items())
    # Collections share all tables except the second face's horizontal metrics.
    entries.sort(key=lambda t: {b"glyf": 0, b"loca": 1}.get(t[0], 2))
    if collection:
        alternate = bytearray(tables[b"hmtx"])
        struct.pack_into(">H", alternate, 4, 750)
        entries.append((b"hmtx", alternate))
    directory = bytearray()
    payload = bytearray()
    for tag, data in entries:
        glyphs = tag in (b"glyf", b"loca")
        version = (0 if glyphs else 1) if tag in replacements else (3 if glyphs else 0)
        directory += bytes([63 | version << 6]) + tag + base128(len(data))
        if tag in replacements:
            data = replacements[tag]
            directory += base128(len(data))
        payload += data
    flavor = sfnt[:4]
    if collection:
        directory += struct.pack(">IB", 65536, 2)
        for i in range(2):
            keys = list(range(len(tables)))
            if i:
                keys[entries.index((b"hmtx", tables[b"hmtx"]))] = len(tables)
            directory += bytes([len(keys)]) + flavor + bytes(keys)
        flavor = b"ttcf"
    assert 0 < len(payload) <= 65536
    packed = ((1 << 20) | (len(payload)-1) << 4).to_bytes(3, "little") + payload + b"\x03"
    length = 48 + len(directory) + len(packed)
    header = struct.pack(">4s4sIHHIIHH5I", b"wOF2", flavor, (length+3) & ~3,
                         len(entries), 0, len(sfnt), len(packed), 1, 0, 0, 0, 0, 0, 0)
    return header + directory + packed + bytes(-length % 4)


if __name__ == "__main__":
    base = writer["make_font"](False)
    Path(sys.argv[2]).write_bytes(wrap(base, transform=True))
    Path(sys.argv[3]).write_bytes(wrap(Path(sys.argv[1]).read_bytes()))
    Path(sys.argv[4]).write_bytes(wrap(base, collection=True))
    Path(sys.argv[5]).write_bytes(wrap(base, metrics=True))
