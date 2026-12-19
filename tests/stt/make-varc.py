"""Generate a nested transform and HVAR fixture from advances.ttf."""
from pathlib import Path
import runpy
import struct
import sys

root = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(root / "varc/make-hvvar-fonts.py"))["read_tables"]
pack = runpy.run_path(str(root / "issue-1441/make-fonts.py"))["pack_font"]
tables = read(Path(sys.argv[1]).read_bytes())


def index(records):
    offsets = [1]
    for r in records:
        offsets.append(offsets[-1] + len(r))
    return struct.pack(">IB", len(records), 1) + bytes(offsets) + b"".join(records)


# GID 4 replaces the weight and transforms about a nonzero center.
# GID 5 composes an outer scale, skew and translation with that transform,
# then draws a sibling with the original coordinates. GID 6 references
# its own underlying glyf outline with a translation.
inner = bytes.fromhex("8f72000100402000") + struct.pack(">7h", -81, 127, 256, 928, 768, 37, 91)
outer = bytes.fromhex("a1300004") + struct.pack(">4h", 44, -7, 640, -128)
sibling = bytes.fromhex("100001") + struct.pack(">h", 415)
base = bytes.fromhex("100006") + struct.pack(">h", -100)
coverage = struct.pack(">5H", 1, 3, 4, 5, 6)
axes = index([bytes([0x80])])
records = index([inner, outer + sibling, base])
tables[b"VARC"] = (struct.pack(">6I", 65536, 24, 0, 0, 24 + len(coverage),
                               24 + len(coverage) + len(axes)) + coverage + axes + records)
Path(sys.argv[2]).write_bytes(pack(tables))
