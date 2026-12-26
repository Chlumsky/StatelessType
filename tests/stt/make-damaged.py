"""Generate fonts with a single defect or rarity that FreeType tolerates.

usage: make-damaged.py advances.ttf cubic.otf variable.otf output [directory]

Each record in the output has a 32-byte name, a big-endian 32-bit length and
the font. Pass a directory to save the fonts as separate files as well.
Only Python's standard library is used.
"""
from pathlib import Path
import struct
import sys
import zlib

pack, unpack = struct.pack, struct.unpack_from
OTTO = 0x4F54544F


def read(path):
    data = Path(path).read_bytes()
    records = [unpack(">4sIII", data, 12 + 16*i) for i in range(unpack(">H", data, 4)[0])]
    return {tag: bytearray(data[start:start + length]) for tag, _, start, length in records}


truetype, cubic, variable = map(read, sys.argv[1:4])
cases = []


def add(name, base, edit=None, version=0x10000, directory=None, cut=0):
    """Apply edit to a copy of the tables and directory to the final records."""
    tables = {tag: bytearray(data) for tag, data in base.items()}
    if edit:
        edit(tables)
    tags = sorted(tables)
    head, body = b"", b""
    for tag in tags:
        record = [12 + 16*len(tags) + len(body), len(tables[tag])]
        body += tables[tag] + bytes(-len(tables[tag]) % 4)
        if directory and tag == directory[0]:
            record = directory[1](*record)
        head += pack(">4s3I", tag, 0, *record)
    font = pack(">I4H", version, len(tags), 0, 0, 0) + head + body
    cases.append((name, font[:len(font) - cut]))


def put(tag, offset, fmt, *values):
    return lambda t: struct.pack_into(">" + fmt, t[tag], offset, *values)


def replace(**tables):
    return lambda t: t.update({tag.encode(): bytearray(data) for tag, data in tables.items()})


def drop(*tags):
    return lambda t: [t.pop(tag, None) for tag in tags]


def both(*edits):
    return lambda t: [edit(t) for edit in edits]


def set_glyph(t, index, data):
    """Replace one outline and rebuild the short loca table."""
    outlines = [t[b"glyf"][2*a:2*b] for a, b in zip(locations, locations[1:])]
    outlines[index] = data + bytes(len(data) % 2)
    offsets = [0]
    for outline in outlines:
        offsets.append(offsets[-1] + len(outline)//2)
    t[b"glyf"] = bytearray().join(outlines)
    t[b"loca"] = bytearray(pack(f">{len(offsets)}H", *offsets))


# Character maps. Segments are (first, last, delta), always without an array.
def format4(segments, length=None):
    n = len(segments)
    first, last, delta = zip(*segments)
    return (pack(">7H", 4, 16 + 8*n if length is None else length, 0, 2*n, 0, 0, 0)
            + pack(f">{n}HH{n}H", *last, 0, *first)
            + pack(f">{n}H", *(d & 65535 for d in delta)) + bytes(2*n))


def cmap(*subtables):
    head, body = pack(">HH", 0, len(subtables)), b""
    for platform, encoding, data in subtables:
        head += pack(">HHI", platform, encoding, 4 + 8*len(subtables) + len(body))
        body += data
    return replace(cmap=head + body)


letters = [(65, 70, -64), (97, 102, -90), (0xffff, 0xffff, 1)]
add("cmap-overlap", truetype, cmap((3, 1, format4([(65, 90, -64), (70, 102, -66), letters[2]]))))
add("cmap-unsorted", truetype, cmap((3, 1, format4([(97, 102, -90), (65, 98, -60), letters[2]]))))
add("cmap-long-length", truetype, cmap((3, 1, format4(letters, 5000))))
add("cmap-short-length", truetype, cmap((3, 1, format4(letters, 20))))
add("cmap-broken-subtable", truetype,
    cmap((3, 1, format4(letters)), (3, 10, pack(">HHIII", 12, 0, 1 << 24, 0, 1))))
add("cmap-all-broken", truetype, cmap((3, 1, format4([(70, 65, 0)]))))

# Table directory. An unknown table stands for any unused optional one.
unused = replace(zzzz=bytes(64))
add("table-offset", truetype, unused, directory=(b"zzzz", lambda o, n: (0x7fffff00, n)))
add("table-length", truetype, unused, directory=(b"zzzz", lambda o, n: (o, 1 << 20)))
add("table-truncated", truetype, unused, cut=32)
add("hmtx-length", truetype, directory=(b"hmtx", lambda o, n: (o, 1 << 24)))
add("version-2", truetype, version=0x20000)

# Horizontal metrics, maxp and glyph locations.
glyphs = unpack(">H", truetype[b"maxp"], 4)[0]
locations = unpack(f">{glyphs + 1}H", truetype[b"loca"])
add("hhea-count", truetype, put(b"hhea", 34, "H", glyphs + 3))
add("hmtx-truncated", truetype, lambda t: t[b"hmtx"].__delitem__(slice(9, None)))
add("maxp-half", truetype, both(drop(b"fpgm", b"prep", b"cvt ", b"cvar"),
                               replace(maxp=pack(">IH", 0x5000, glyphs))))
add("loca-descending", truetype, put(b"loca", 2*5, "H", locations[4] - 3))
add("loca-last", truetype, put(b"loca", 2*glyphs, "H", 0xffff))
add("loca-range", truetype, put(b"loca", 2*5, "H", 0xfff0))
add("loca-short", truetype, lambda t: t[b"loca"].__delitem__(slice(-8, None)))
add("loca-format", truetype, both(put(b"head", 50, "h", 2),
    replace(loca=pack(f">{glyphs + 1}I", *(2*x for x in locations)))))
add("composite-count", truetype, put(b"glyf", 2*locations[4], "h", -2))
# Component flags follow the ten-byte header. Glyph 4 has an XY scale.
add("composite-scales", truetype, put(b"glyf", 2*locations[4] + 10, "H", 0x43 | 0x80))
add("composite-code", truetype, put(b"glyf", 2*locations[13] + 16, "H", 0xffff))

# Variations. Table layouts match make-font.py.
add("fvar-instances", truetype, put(b"fvar", 12, "HH", 1, 2))
add("fvar-range", truetype, put(b"fvar", 20, "i", 0x7fff0000))
add("fvar-version", truetype, put(b"fvar", 0, "I", 0x20000))
add("avar-axes", truetype, put(b"avar", 6, "H", 7))
add("avar-segments", truetype, put(b"avar", 8, "H", 0x7000))
add("avar-store", truetype, put(b"avar", len(truetype[b"avar"]) - 32, "H", 9))
add("MVAR-record", truetype, put(b"MVAR", 18, "H", 9))
add("MVAR-store", truetype, put(b"MVAR", 20, "H", 9))
add("HVAR-items", truetype, put(b"HVAR", 8, "I", 0))
add("HVAR-map", truetype, put(b"HVAR", len(truetype[b"HVAR"]) - 1, "B", 255))
add("HVAR-version", truetype, put(b"HVAR", 0, "H", 9))
add("VVAR-version", truetype, put(b"VVAR", 0, "H", 9))
add("cvar-version", truetype, put(b"cvar", 0, "I", 0x20000))
add("cvar-deltas", truetype, put(b"cvar", 15, "B", 0x7f))
# This gvar has long offsets. The end of glyph 1 moves before its start.
add("gvar-descending", truetype, put(b"gvar", 20 + 4*2, "I", 5))
# Glyph 1 lists points 0, 2 and 5 with byte deltas after an eight-byte header.
start = unpack(">I", truetype[b"gvar"], 16)[0] + unpack(">I", truetype[b"gvar"], 24)[0] + 8
add("gvar-point", truetype, put(b"gvar", start + 4, "B", 200))
add("gvar-deltas", truetype, put(b"gvar", start + 5, "B", 0x7f))
add("VARC-header", truetype, replace(VARC=pack(">6I", 0x90000, *[24]*5)))

# Long deltas may exceed 16 bits. This widens advances by 40,000 units.
region = pack(">HHhhh", 1, 1, 0, 16384, 16384)
store = pack(">HIHI", 1, 12, 1, 22) + region + pack(">4Hi", 1, 0x8001, 1, 0, 40000)
add("HVAR-long", truetype, replace(HVAR=pack(">5I", 0x10000, 20, 20 + len(store), 0, 0)
                                       + store + pack(">BBHB", 0, 0, 1, 0)))


# Valid stores can use one subtable many times. The larger one repeats more
# region indices than the engine checks in advance. The deltas add 100 units.
def shared_store(regions, subtables):
    offset = 8 + 4*subtables
    data = pack(f">3H{regions}H", 1, 0, regions, *range(regions))
    data += pack(f">{regions}b", *[100//regions or 1]*min(regions, 100), *[0]*(regions - 100))
    start = offset + 4 + 6*regions
    return (pack(f">HIH{subtables}I", 1, offset, subtables, *[start]*subtables)
            + pack(">HH", 1, regions) + pack(">hhh", 0, 16384, 16384)*regions + data)


for name, store in ("HVAR-shared", shared_store(20, 60)), ("HVAR-shared-more", shared_store(1000, 1200)):
    add(name, truetype, replace(HVAR=pack(">5I", 0x10000, 20, 20 + len(store), 0, 0)
                                + store + pack(">BBHB", 0, 0, 1, 0)))
add("MVAR-shared", truetype, replace(MVAR=pack(">I4H4sHH", 0x10000, 0, 8, 1, 20, b"hasc", 0, 0)
                                     + shared_store(20, 60)))


# Adjusted metrics remain 16-bit fields and wrap around.
def wrapped(t):
    os2 = bytearray(96)
    for offset, value in (0, 2), (4, 400), (6, 5), (26, 50), (28, 258), (68, 800), (70, -200), (86, 518), (88, 768):
        struct.pack_into(">h", os2, offset, value)
    deltas = {b"cpht": 32767, b"hasc": 32767, b"hdsc": -32768, b"hlgp": 40000, b"stro": 32500,
              b"strs": 32767, b"undo": -32768, b"unds": 32767, b"xhgt": -40000}
    records = b"".join(pack(">4sHH", tag, 0, i) for i, tag in enumerate(deltas))
    items = pack(f">4H{len(deltas)}i", len(deltas), 0x8001, 1, 0, *deltas.values())
    t[b"OS/2"] = os2
    t[b"post"] = pack(">Iihh", 0x30000, 0, -122, 100) + bytes(20)
    t[b"MVAR"] = (pack(">I4H", 0x10000, 0, 8, len(deltas), 12 + len(records)) + records
                  + pack(">HIHI", 1, 12, 1, 22) + region + items)


add("MVAR-wrap", truetype, wrapped)

# Two axes share a tag. The second reuses the regions of the first.
def repeated(t):
    axis = t[b"fvar"][16:36]
    t[b"fvar"] = pack(">I6H", 0x10000, 16, 2, 2, 20, 0, 12) + 2*axis
    for tag in (b"avar", b"HVAR", b"VVAR", b"MVAR", b"cvar"):
        t.pop(tag)
    # One tuple per axis moves the point list of glyph 1 by different deltas.
    points = bytes.fromhex("01 00 00")
    tuples = [points + pack(">BbBb", 0, 60, 0, 30), points + pack(">BbBb", 0, -35, 0, 90)]
    headers = b"".join(pack(">HH2h", len(d), 0xa000, *peak)
                       for d, peak in zip(tuples, [(16384, 0), (0, 16384)]))
    data = pack(">HH", 2, 4 + len(headers)) + headers + b"".join(tuples)
    data += bytes(len(data) % 2)
    offsets = [0, 0] + [len(data)//2]*(glyphs - 1)
    t[b"gvar"] = (pack(">IHHIHHI", 0x10000, 2, 0, 20, glyphs, 0, 20 + 2*len(offsets))
                  + pack(f">{len(offsets)}H", *offsets) + data)


add("axis-repeated", truetype, repeated)


# All settings below 90% map to the default design, whose negative odd
# coordinates round differently from varied ones at a scale of one half.
def flat(t):
    t[b"avar"] = bytearray(pack(">I3H10h", 0x10000, 0, 1, 5, -16384, -16384,
                                -14746, 0, 0, 0, 14746, 0, 16384, 16384))
    outline = pack(">5hHH3B6h", 1, -101, -51, 99, 301, 2, 0, 1, 1, 1,
                   -101, 200, -100, -51, 0, 352)
    set_glyph(t, 1, outline)


add("avar-flat", truetype, flat)

# CFF glyph counts, a second outline format and a missing or damaged fvar.
count = unpack(">H", cubic[b"maxp"], 4)[0]
add("CFF-more-glyphs", cubic, put(b"maxp", 4, "H", count + 5), OTTO)
add("CFF-fewer-glyphs", cubic, put(b"maxp", 4, "H", count - 1), OTTO)
add("CFF-and-glyf", cubic, lambda t: t.update({k: truetype[k] for k in (b"glyf", b"loca")}), OTTO)
add("CFF2-static", variable, drop(b"fvar"), OTTO)
add("CFF2-fvar", variable, put(b"fvar", 0, "I", 0x20000), OTTO)


# Auto-hinter references. Capitals use glyph 1, lowercase letters glyph 2.
def jagged(points):
    """A rectangle with a sawtooth outline, still a valid letter shape."""
    side = points // 4
    p = [(60 + 9*(i % 2), 500*i//side) for i in range(side)]
    p += [(60 + 430*i//side, 500 + 9*(i % 2)) for i in range(side)]
    p += [(490 + 9*(i % 2), 500 - 500*i//side) for i in range(side)]
    p += [(490 - 430*i//side, 9*(i % 2)) for i in range(side)]
    xs, ys = zip(*p)
    deltas = [[b - a for a, b in zip((0, *v), v)] for v in (xs, ys)]
    return (pack(">5hHH", 1, min(xs), min(ys), max(xs), max(ys), len(p) - 1, 0)
            + bytes([1])*len(p) + b"".join(pack(f">{len(p)}h", *d) for d in deltas))


def detailed(points):
    def edit(t):
        outline = jagged(points)
        t[b"glyf"] = outline + outline
        t[b"loca"] = bytearray(pack(">15I", 0, 0, len(outline), *[2*len(outline)]*12))
        t[b"head"][50:52] = pack(">h", 1)
        t[b"maxp"] = bytearray(pack(">I14H", 0x10000, 14, points, 1, *[0]*11))
        drop(b"fpgm", b"prep", b"cvt ", b"cvar", b"gvar", b"fvar", b"avar", b"HVAR", b"VVAR", b"MVAR")(t)
    return edit


add("auto-detailed", truetype, detailed(3000))
add("auto-reference", truetype, put(b"glyf", 2*locations[2] + 10, "H", 0xfff0))


# An outline shifts the origin of its sbix graphic by the left side bearing
# and the bottom of its box. Glyph 4 is a duplicate without an own outline.
def graphics(t):
    def chunk(tag, data):
        return pack(">I", len(data)) + tag + data + pack(">I", zlib.crc32(tag + data))

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress((bytes([0]) + bytes([9, 80, 200, 255])*2)*2)) + chunk(b"IEND", b""))
    records = [b"", pack(">hh4s", 1, -1, b"png ") + png, b"", b"", pack(">hh4sH", 0, 0, b"dupe", 1)]
    offsets = [64]
    for record in records + [b""]*(glyphs - len(records)):
        offsets.append(offsets[-1] + len(record))
    t[b"sbix"] = pack(">HHIIHH", 1, 1, 1, 12, 12, 72) + pack(">15I", *offsets) + b"".join(records)
    outline = pack(">5hHH3B6h", 1, 0, -170, 200, 400, 2, 0, 1, 1, 1, 0, 200, -100, -170, 0, 570)
    set_glyph(t, 1, outline)
    # Two long metrics with bearings of zero and 250 units (three pixels).
    t[b"hhea"][34:36] = pack(">H", 2)
    t[b"hmtx"] = bytearray(pack(">HhHh", 300, 0, 601, 250) + bytes(2*(glyphs - 2)))


add("sbix-origin", truetype, both(graphics, drop(b"fvar", b"gvar", b"avar", b"cvar", b"HVAR", b"VVAR", b"MVAR")))

with open(sys.argv[4], "wb") as output:
    for name, font in cases:
        assert len(name) < 32
        output.write(name.encode().ljust(32, b"\0") + pack(">I", len(font)) + font)
if len(sys.argv) > 5:
    Path(sys.argv[5]).mkdir(parents=True, exist_ok=True)
    for name, font in cases:
        (Path(sys.argv[5]) / (name + ".ttf")).write_bytes(font)
