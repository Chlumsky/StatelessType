"""Run independent format checks across a directory of local OpenType files."""
import argparse
from pathlib import Path
from run import difference, probe

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("directory", type=Path)
parser.add_argument("--pattern", default="*.otf")
args = parser.parse_args()
total = files = 0
for font in sorted(args.directory.glob(args.pattern)):
    for mode in ("geometry", "native", "mono", "lcd", "lcd_v", "light", "auto-native", "dark-native"):
        expected = probe("reference", mode, font)
        error = difference(expected, probe("candidate", mode, font))
        cases = sum(line.startswith(b"case ") for line in expected)
        if error or not cases:
            raise SystemExit(f"{font} {mode}: {error or 'no coverage'}")
        total += cases
    files += 1
if not files:
    raise SystemExit("No fonts matched")
print(f"{total} cases on {files} fonts matched")
