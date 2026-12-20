"""Build a portable small TrueType corpus using the regression SFNT writer."""
from pathlib import Path
import runpy
import struct
import sys

writer = runpy.run_path(str(Path(__file__).parents[1] / "issue-1441" / "make-fonts.py"))
base = writer["make_font"](False)
tables = {}
for i in range(struct.unpack_from(">H", base, 4)[0]):
    tag, _, start, length = struct.unpack_from(">4sIII", base, 12 + i * 16)
    tables[tag] = base[start:start + length]
del tables[b"GSUB"]


def simple(points):
    flags, xs, ys = bytearray(), bytearray(), bytearray()
    last_x = last_y = 0
    for x, y, on in points:
        flag = on
        for axis, delta, buf in [(0, x-last_x, xs), (1, y-last_y, ys)]:
            if not delta:
                flag |= 16 << axis
            elif abs(delta) < 256:
                flag |= (2 | (16 if delta > 0 else 0)) << axis
                buf.append(abs(delta))
            else:
                buf.extend(struct.pack(">h", delta))
        flags.append(flag)
        last_x, last_y = x, y
    xx, yy, _ = zip(*points)
    return (struct.pack(">5hHH", 1, min(xx), min(yy), max(xx), max(yy),
                        len(points)-1, 0) + flags + xs + ys)


def compound(*parts):
    return struct.pack(">5h", -1, 0, -200, 900, 1000) + b"".join(parts)


glyphs = [
    b"",
    simple([(0, 0, 1), (250, 700, 0), (500, 700, 0), (500, 0, 1)]),
    simple([(-100, 0, 0), (0, 220, 0), (100, 0, 0), (0, -50, 0)]),
    compound(struct.pack(">HHbb", 0x222, 1, 0, 0),
             struct.pack(">HHhhh", 0x0b, 2, 275, 690, 8192)),
    compound(struct.pack(">HHhhhh", 0x43, 3, 10, 20, 8192, 12288)),
    compound(struct.pack(">HHbb", 0x22, 1, 0, 0),
             struct.pack(">HHBB", 0, 2, 2, 0)),
    compound(struct.pack(">HHhhhhhh", 0x83, 1, 550, 0, 0, 16384, -16384, 0)),
    simple([(0, 0, 1), (500, 300, 0), (10, 500, 1)]),
    compound(struct.pack(">HHhhh", 0x80b, 1, 100, -20, 8192)),
]
# Keep the original cmap's glyph IDs valid and include repeated flag runs.
glyphs.append(struct.pack(">5hHHBB8h", 1, 0, 0, 500, 700, 3, 0, 9, 3,
                          0, 0, 500, 0, 0, 700, 0, -700))
# Function 0 moves point zero vertically to the value in storage slot 0.
# The size program initializes storage. Glyph 12 poisons storage and CVT
# so loads of 10/11 after 12 expose accidental shared writes.
tables[b"fpgm"] = bytes.fromhex("b0 00 2c 00 b1 00 00 43 48 2d")
tables[b"cvt "] = struct.pack(">h", 62)
tables[b"prep"] = bytes.fromhex("b1 00 80 42")
programs = ["b0 00 2b", "00 b1 00 00 45 48", "b1 00 c0 42 b1 00 c0 44"]
for instructions in programs:
    code = bytes.fromhex(instructions)
    outline = writer["glyph"](700)
    glyphs.append(outline[:14] + struct.pack(">H", len(code)) + code + outline[16:])
glyphs.append(compound(struct.pack(">HHbbH", 0x102, 10, 0, 0, 4),
                       bytes.fromhex("b1 00 30 48")))
offsets = [0]
glyf = bytearray()
for glyph in glyphs:
    glyf.extend(glyph)
    glyf.extend(bytes(len(glyf) % 2))
    offsets.append(len(glyf) // 2)
tables[b"glyf"] = glyf
tables[b"loca"] = struct.pack(">15H", *offsets)
tables[b"head"] = tables[b"head"][:8] + bytes(4) + tables[b"head"][12:50] + bytes(4)
tables[b"hhea"] = tables[b"hhea"][:34] + struct.pack(">H", 3)
tables[b"hmtx"] = struct.pack(">HhHhHh", 300, 0, 601, 0, 475, -100) + bytes(22)
tables[b"maxp"] = struct.pack(">I14H", 0x10000, 14, 8, 2, 8, 2, 2, 4, 1, 1, 0, 16, 8, 2, 2)
# Vary the first contour, phantom advances, a component translation and
# the CVT read by glyph 11. The midpoint maps to 0.75 through avar.
tables[b"fvar"] = struct.pack(">I6H4s3iHH", 0x10000, 16, 2, 1, 20, 0, 8,
                              b"wght", 100 << 16, 400 << 16, 900 << 16, 0, 256)
tables[b"avar"] = struct.pack(">I3H8h", 0x10000, 0, 1, 4, -16384, -16384,
                              0, 0, 8192, 12288, 16384, 16384)


def variation(payload):
    return struct.pack(">4H", 1, 8, len(payload), 0x2000) + payload


records = [b""] * len(glyphs)
records[0] = variation(bytes.fromhex("01 00 01 00 50 80"))
records[1] = variation(bytes.fromhex("03 02 00 02 03 02 20 60 70 02 00 50 00"))
records[3] = variation(bytes.fromhex("01 00 01 00 50 00 e0"))
starts = [0]
for record in records:
    starts.append(starts[-1] + len(record))
tables[b"gvar"] = (struct.pack(">IHHIHHI15Ih", 0x10000, 1, 1, 80, 14, 1, 82,
                               *starts, 16384) + b"".join(records))
tables[b"cvar"] = struct.pack(">I5H3B", 0x10000, 1, 14, 3, 0xa000, 16384, 0, 0, 63) + bytes(1)
# Single-region ItemVariationStore raising the ascender by 100 units.
store = (struct.pack(">HIHI", 1, 12, 1, 22) +
         struct.pack(">HHhhh", 1, 1, 0, 16384, 16384) +
         struct.pack(">HHHHh", 1, 1, 1, 0, 100))
tables[b"MVAR"] = struct.pack(">I4H4sHH", 0x10000, 0, 8, 1, 20, b"hasc", 0, 0) + store
# Sorted, ignored vertical, unsorted additive and overriding kern subtables.
def kern(flags, pairs):
    return struct.pack(">7H", 0, 14 + 6*len(pairs), flags, len(pairs), 0, 0, 0) + b"".join(
        struct.pack(">HHh", *pair) for pair in pairs)


tables[b"kern"] = (struct.pack(">HH", 0, 4)
    + kern(1, [(1, 2, -74), (2, 1, 48)])
    + kern(0, [(1, 2, 500)])
    + kern(1, [(2, 1, -8), (1, 2, -15)])
    + kern(9, [(2, 1, 25)]))
Path(sys.argv[1]).write_bytes(writer["pack_font"](tables))

if len(sys.argv) > 2:
    # Glyph 11 reads the lower vertical phantom, glyph 12 GETVARIATION.
    # Preserve instruction lengths to reuse the original loca table.
    for gid, code in [(11, "00 b1 00 0b 46 48"), (12, "00 b0 00 91 b0 ff 62 48")]:
        program = bytes.fromhex(code)
        start = offsets[gid] * 2 + 16
        length = struct.unpack_from(">H", glyf, start - 2)[0]
        assert len(program) <= length
        glyf[start:start + length] = program + bytes(length - len(program))
    # Same outlines with mapped advances overriding gvar phantoms.
    # A one-entry map repeats its last index for all remaining glyphs.
    index_map = struct.pack(">BBHB", 0, 0, 1, 0)
    tables[b"HVAR"] = struct.pack(">5I", 0x10000, 20, 20 + len(store), 0, 0) + store + index_map
    tables[b"VVAR"] = struct.pack(">6I", 0x10000, 24, 24 + len(store), 0, 0, 0) + store + index_map
    tables[b"vhea"] = tables[b"hhea"][:34] + struct.pack(">H", 1)
    tables[b"vmtx"] = struct.pack(">H14h", 1000, *([120] * 14))
    # avar v2 adds a delta in F2DOT14 units after the segment map.
    avar = struct.pack(">I", 0x20000) + tables[b"avar"][4:]
    tables[b"avar"] = avar + struct.pack(">II", 0, len(avar) + 8) + store
    Path(sys.argv[2]).write_bytes(writer["pack_font"](tables))

if len(sys.argv) > 3:
    # An odd maxPoints tests the exact varied scratch recommendation.
    last = simple([(10*i, 200*(i%2), 1) for i in range(65)])
    glyf[offsets[-2]*2:] = last + bytes(len(last)%2)
    offsets[-1] = len(glyf)//2
    tables[b"loca"] = struct.pack(">15H", *offsets)
    tables[b"maxp"] = tables[b"maxp"][:6] + struct.pack(">H",65) + tables[b"maxp"][8:]
    # Hidden weight axis and a named instance with an optional PS name.
    tables[b"fvar"] = struct.pack(">I6H4s3iHHHHiH", 0x10000, 16, 2, 1, 20, 1, 10,
                                  b"wght", 100 << 16, 400 << 16, 900 << 16,
                                  1, 256, 257, 0, 900 << 16, 258)
    os2 = bytearray(96)
    struct.pack_into(">H", os2, 0, 4)
    struct.pack_into(">hh", os2, 26, 22, 210)
    struct.pack_into(">hh", os2, 86, 450, 700)
    tables[b"OS/2"] = os2
    tables[b"post"] = struct.pack(">Iihh", 0x30000, 0, -154, 102) + bytes(20)
    deltas = [(b"cpht", 7), (b"hasc", 100), (b"hdsc", -8), (b"hlgp", 5),
              (b"stro", 12), (b"strs", 9), (b"undo", 48), (b"unds", -31), (b"xhgt", 21)]
    records = b"".join(struct.pack(">4sHH", tag, 0, i) for i, (tag, _) in enumerate(deltas))
    data = struct.pack(">4H", len(deltas), 1, 1, 0)
    data += b"".join(struct.pack(">h", d) for _, d in deltas)
    tables[b"MVAR"] = (struct.pack(">I4H", 0x10000, 0, 8, len(deltas), 12 + len(records))
                       + records + store[:22] + data)
    Path(sys.argv[3]).write_bytes(writer["pack_font"](tables))
