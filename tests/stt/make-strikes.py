"""Embedded bitmaps with the same five-by-three mask in all index formats."""
from pathlib import Path
import runpy
import struct
import sys
import gzip
import zlib

writer = runpy.run_path(str(Path(__file__).parents[1] / "issue-1441" / "make-fonts.py"))
base = writer["make_font"](False)
tables = {}
for i in range(struct.unpack_from(">H", base, 4)[0]):
    tag, _, start, length = struct.unpack_from(">4sIII", base, 12 + i * 16)
    tables[tag] = base[start:start + length]

pack = struct.pack
small = bytes([3, 5, 255, 2, 6])
big = small + bytes([0, 0, 7])
aligned = bytes([0xa8, 0x50, 0xf8])
packed = bytes([0xaa, 0xbe])
images = bytearray(pack(">I", 0x20000))
ranges, subs = bytearray(), bytearray()
for i, (fmt, image) in enumerate([(1, small + aligned), (5, packed), (2, small + packed),
                                  (6, big + aligned), (5, packed)], 1):
    gid = 2 * i
    ranges += pack(">HHI", gid - (i >= 4), gid, 56 + len(subs))
    subs += pack(">HHI", i, fmt, len(images))
    subs += [pack(">II", 0, len(image)), pack(">I", len(image)) + big,
             pack(">HH", 0, len(image)), pack(">I4H", 1, gid, 0, 0xffff, len(image)),
             pack(">I", len(image)) + big + pack(">IH", 1, gid)][i - 1]
    images += image


def location(version, data, count, depth):
    return (pack(">5I", version, 1, 56, len(data), count) + bytes(4)
            + bytes([10, 254, 8]) + bytes(21) + pack(">HH4B", 2, 12, 12, 12, depth, 1) + data)


for gid, fmt, metrics in [(11, 8, small + bytes(1)), (12, 9, big)]:
    record = metrics + pack(">HHbb", 1, 2 if gid == 11 else 11, 0, 0)
    ranges += pack(">HHI", gid, gid, 56 + len(subs))
    subs += pack(">HHIII", 1, fmt, len(images), 0, len(record))
    images += record

tables[b"EBLC"] = location(0x20000, ranges + subs, 7, 1)
tables[b"CPAL"] = pack(">HHHHIH8B", 0, 2, 1, 2, 14, 0, 9, 77, 255, 128, 83, 55, 11, 196)
# A legacy two-layer glyph and a v1 PaintGlyph pointing at PaintSolid.
tables[b"COLR"] = (pack(">HHIIH5I7H", 1, 1, 34, 40, 2, 48, 0, 0, 0, 0, 1, 0, 2, 2, 0, 3, 1)
                   + pack(">IHI", 1, 4, 10) + bytes.fromhex("0a 00 00 06 00 03 02 00 01 40 00"))
document = b'<svg xmlns="http://www.w3.org/2000/svg"/>'
compressed = gzip.compress(document, mtime=0)
tables[b"SVG "] = (pack(">HIIH", 0, 10, 0, 2) +
                   pack(">HHII", 2, 3, 26, len(document)) +
                   pack(">HHII", 5, 6, 26 + len(document), len(compressed)) +
                   document + compressed)
tables[b"EBDT"] = images
Path(sys.argv[1]).write_bytes(writer["pack_font"](tables))

# Apple bitmap-only variant, with bhed and no scalable metrics.
bitmap_only = {k: v for k,v in tables.items() if k in
               (b"head", b"maxp", b"name", b"cmap", b"EBLC", b"EBDT")}
bitmap_only[b"bloc"] = bitmap_only.pop(b"EBLC")
bitmap_only[b"bdat"] = bitmap_only.pop(b"EBDT")
Path(sys.argv[4]).write_bytes(writer["pack_font"](bitmap_only).replace(b"head",b"bhed",1))


def chunk(tag, data):
    return pack(">I", len(data)) + tag + data + pack(">I", zlib.crc32(tag + data))


raw = b"".join(bytes([0]) + bytes([255, 0, 1, 128, 0, 255, 77, 255]) for _ in range(2))
compressed = zlib.compress(raw)
png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)) +
       chunk(b"IDAT", compressed[:4]) + chunk(b"IDAT", compressed[4:]) + chunk(b"IEND", b""))
# Same pixels via indexed transparency, Adam7, and all filter predictors.
signature = png[:8]
def encoded(ihdr, pixels, extra=b""):
    return (signature + chunk(b"IHDR", pack(">IIBBBBB", 2, 2, *ihdr)) + extra
            + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


indexed = encoded((1, 3, 0, 0, 0), b"\0@\0@",
                  chunk(b"PLTE", bytes([255, 0, 1, 0, 255, 77])) + chunk(b"tRNS", bytes([128, 255])))
row = raw[1:9]
interlaced = encoded((8, 6, 0, 0, 1), b"\0" + row[:4] + b"\0" + row[4:] + b"\0" + row)
sub = row[:4] + bytes((a-b)%256 for a,b in zip(row[4:], row[:4]))
average = bytes((x-((row[i-4] if i>=4 else 0)+x)//2)%256 for i,x in enumerate(row))
filtered = encoded((8, 6, 0, 0, 0), b"\1" + sub + b"\3" + average)
paeth = encoded((8, 6, 0, 0, 0), b"\2" + row + b"\4" + bytes(8))
offsets = [0]
records = bytearray()
for image in [png, indexed, interlaced, filtered, paeth]:
    records += bytes([2, 2, 255, 2, 6]) + pack(">I", len(image)) + image
    offsets.append(len(records))
tables[b"CBDT"] = pack(">I", 0x30000) + records
tables[b"CBLC"] = location(0x30000, pack(">HHIHHI6I", 2, 6, 8, 1, 17, 4, *offsets), 1, 32)
Path(sys.argv[2]).write_bytes(writer["pack_font"](tables))

for tag in (b"EBLC", b"EBDT", b"CBLC", b"CBDT"):
    del tables[tag]
records = [b"", b"", pack(">hh4s", -1, 0, b"png ") + png,
           pack(">hh4sH", 0, 0, b"dupe", 2), pack(">hh4sH", 0, 0, b"flip", 3)]
offsets = [64]
for image in records + [b""] * (14 - len(records)):
    offsets.append(offsets[-1] + len(image))
tables[b"sbix"] = pack(">HHIIHH15I", 1, 1, 1, 12, 12, 72, *offsets) + b"".join(records)
Path(sys.argv[3]).write_bytes(writer["pack_font"](tables))
