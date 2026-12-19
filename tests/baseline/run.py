"""Compare the pinned engine against the current tree. No third-party modules."""
import argparse
from collections import defaultdict
import hashlib
from itertools import zip_longest
import json
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys

from build import HERE, OUT, PIN


def probe(engine, action, font, payload=None):
    exe = OUT / engine / "bin" / ("probe.exe" if sys.platform == "win32" else "probe")
    try:
        return subprocess.check_output([exe, action, font], input=payload, timeout=120).splitlines()
    except subprocess.CalledProcessError as error:
        sys.exit(f"{engine} {action} failed on {font}: exit 0x{error.returncode & 0xffffffff:08x}")
    except subprocess.TimeoutExpired:
        sys.exit(f"{engine} {action} timed out on {font}")


def difference(expected, actual):
    case = "font"
    for lhs, rhs in zip_longest(expected, actual):
        if lhs == rhs:
            if lhs.startswith(b"case "):
                case = lhs.decode()
            continue
        if lhs and rhs and lhs.startswith(b"row ") and rhs.startswith(b"row "):
            _, y, a = lhs.split()
            _, yy, b = rhs.split()
            if y == yy and len(a) == len(b):
                for x, (before, after) in enumerate(zip(bytes.fromhex(a.decode()),
                                                       bytes.fromhex(b.decode()))):
                    if before != after:
                        return (f"{case}: sample x={x} y={int(y)} "
                                f"reference={before} candidate={after}")
        return f"{case}: reference={lhs!r} candidate={rhs!r}"
    return None


def negative_control(records):
    # Flip one bit in a real nonempty coverage row. Check the diagnostics
    # too, so comparing only metrics or opaque hashes cannot pass this test.
    changed = records.copy()
    for i, line in enumerate(records):
        if line.startswith(b"row "):
            _, y, row = line.split()
            samples = bytearray.fromhex(row.decode())
            x = len(samples) // 2
            samples[x] ^= 1
            changed[i] = b"row " + y + b" " + samples.hex().encode()
            msg = difference(records, changed)
            if not msg or f"sample x={x} y={int(y)} " not in msg:
                raise RuntimeError("Single-sample mismatch was missed")
            print("Negative control caught:", msg)
            return
    raise RuntimeError("No coverage samples in reference output")


def corpus():
    data = HERE.parent / "data"
    variable = OUT / "issue-1488.otf"
    subprocess.run([sys.executable, HERE.parent / "issue-1488" / "make-fonts.py",
                    variable], check=True)
    cff = OUT / "cubic.otf"
    subprocess.run([sys.executable, HERE.parent / "issue-1494" / "make-fonts.py",
                    cff, "--cubic"], check=True)
    matrix = OUT / "matrix.otf"
    subprocess.run([sys.executable, HERE.parent / "issue-1494/make-fonts.py", matrix, "--matrix"], check=True)
    cid = OUT / "cid.otf"
    subprocess.run([sys.executable, HERE.parent / "issue-1494/make-fonts.py", cid, "--cid"], check=True)
    large = OUT / "large-em.otf"
    subprocess.run([sys.executable, HERE.parent / "issue-1488" / "make-fonts.py",
                    large, "4000"], check=True)
    outlines = OUT / "outlines.ttf"
    advances = OUT / "advances.ttf"
    subprocess.run([sys.executable, HERE.parent / "stt" / "make-font.py", outlines, advances],
                   check=True)
    nested = OUT / "varc-nested.ttf"
    subprocess.run([sys.executable, HERE.parent / "stt/make-varc.py", advances, nested], check=True)
    hv = [OUT / f"varc-static-{axis}var.ttf" for axis in "hv"]
    subprocess.run([sys.executable, HERE.parent / "varc/make-hvvar-fonts.py",
                    data / "varc-static-gvar.ttf", *hv], check=True)
    return [variable, large, cff, matrix, outlines, advances, cid, nested, *hv,
            *sorted(data.glob("varc-*.ttf")), *sorted(data.glob("varc-*.otf"))]


def benchmark(font, glyph=None):
    series = defaultdict(dict)
    # Alternate which engine runs first to spread scheduling and thermal noise.
    engines = ("reference", "candidate")
    for trial in range(9):
        for engine in (engines if trial % 2 == 0 else engines[::-1]):
            for record in probe(engine, "bench" if glyph is None else f"bench:{glyph}", font):
                gid, ppem, stage, ns = record.decode().split()
                key = f"gid={gid} ppem={ppem} {stage}"
                series[key].setdefault(engine, []).append(float(ns))
    if len(series) != 6:
        raise RuntimeError("Missing benchmark stage")
    for key, times in series.items():
        if any(len(times[e]) != 9 for e in ("reference", "candidate")):
            raise RuntimeError("Incomplete benchmark")
        ref, cur = median(times["reference"]), median(times["candidate"])
        noisy = any(median(abs(t - median(s)) for t in s) > median(s) * 0.05
                    for s in times.values())
        print(f"  {key:30} {ref:9.1f} -> {cur:9.1f} ns/glyph ({cur/ref-1:+.1%})",
              "noisy" if noisy else "")
    return series


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--metadata-only", action="store_true", help="compare only face metadata, line metrics and character maps")
    mode.add_argument("--geometry-only", action="store_true", help="compare unhinted OpenType decoding, paths and rasterization")
    mode.add_argument("--hinting-only", action="store_true", help="compare native hinting in five raster modes")
    mode.add_argument("--variations-only", action="store_true", help="compare variable OpenType outlines, metrics, hinting and pixels")
    mode.add_argument("--bench-open", action="store_true", help="time opening and destroying supplied faces")
    mode.add_argument("--bench", action="store_true", help="time each supplied font or the generated CFF2 fixture")
    mode.add_argument("--auto-only", action="store_true", help="compare forced auto-hinting in five modes")
    mode.add_argument("--dark-only", action="store_true", help="compare Adobe CFF stem darkening")
    parser.add_argument("--bench-glyph", type=int, help="override benchmark glyph ID")
    parser.add_argument("fonts", nargs="*", type=Path, help="additional scalable font files")
    args = parser.parse_args()
    if args.auto_only or args.dark_only:
        args.hinting_only = True
    if args.bench_glyph is not None and (not args.bench or not 0 <= args.bench_glyph <= 65535):
        parser.error("--bench-glyph requires --bench and a 16-bit glyph ID")
    report = {"reference": PIN, "platform": platform.platform(), "fonts": []}
    if args.bench_open:
        if not args.fonts:
            parser.error("--bench-open needs at least one font")
        for font in args.fonts:
            times = defaultdict(list)
            for i in range(9):
                engines = ("reference", "candidate")
                for engine in (engines if i % 2 == 0 else engines[::-1]):
                    times[engine].append(float(probe(engine, "bench-open", font)[0]))
            ref, cur = median(times["reference"]), median(times["candidate"])
            print(f"{font.name}: {ref:.1f} -> {cur:.1f} us/face ({cur/ref-1:+.1%})")
            report["fonts"].append({"font": font.name, "us_per_face": times})
        (OUT / "bench-open.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        return
    fixtures = corpus()
    if not any((args.metadata_only, args.geometry_only, args.hinting_only, args.variations_only)):
        # No installed fonts or shaper needed for custom LCD coverage in CI.
        for fixture in fixtures[:6]:
            for lcd in range(1,5):
                payload = f"1056 0 3 {lcd}\n1 0 0\n1 -17 31\n1 47 -5\n".encode()
                expected = probe("reference" if lcd == 1 else "reference-fir", "shaped", fixture, payload)
                error = difference(expected, probe("candidate", "shaped", fixture, payload))
                if error or sum(s.startswith(b"case ") for s in expected) != 6:
                    sys.exit(f"{fixture} LCD {lcd}: {error or 'missing coverage'}")
        print("Custom LCD: 144 tiles matched")
    for i, font in enumerate(fixtures + args.fonts):
        item = {"font": font.name, "sha256": hashlib.sha256(font.read_bytes()).hexdigest()}
        require_varc = i < len(fixtures) and font.name.startswith("varc-")
        if args.variations_only:
            item["variation_cases"] = item["variation_samples"] = 0
            for variant in ("1", "2", "3"):
                for target in ("geometry", "native", "mono", "lcd", "lcd_v", "light"):
                    action = variant + target
                    expected = probe("reference", action, font)
                    error = difference(expected, probe("candidate", action, font))
                    if error:
                        sys.exit(f"{font} variation {variant} {target}: {error}")
                    if not expected:
                        break
                    item["variation_cases"] += sum(line.startswith(b"case ") for line in expected)
                    item["variation_samples"] += sum(len(line.split()[2]) // 2 for line in expected
                                                     if line.startswith(b"row "))
                if not expected:
                    if target != "geometry" or variant != "1":
                        sys.exit(f"Missing variation coverage for {font}")
                    break
            if font in (OUT / "outlines.ttf", OUT / "advances.ttf", OUT / "issue-1488.otf", OUT / "large-em.otf") and not item["variation_samples"]:
                sys.exit("Missing variable OpenType fixture coverage")
            if require_varc and "static" not in font.name and "short-cff2" not in font.name and not item["variation_cases"]:
                sys.exit(f"Missing variable VARC coverage for {font}")
            report["fonts"].append(item)
            continue
        if not args.metadata_only and not args.hinting_only:
            geometry = probe("reference", "geometry", font)
            error = difference(geometry, probe("candidate", "geometry", font))
            if error:
                sys.exit(f"{font} native decoding: {error}")
            item["geometry_cases"] = sum(line.startswith(b"case ") for line in geometry)
            item["geometry_samples"] = sum(len(line.split()[2]) // 2 for line in geometry
                                           if line.startswith(b"row "))
            if font in (OUT / "outlines.ttf", OUT / "cubic.otf", OUT / "cid.otf", OUT / "matrix.otf", OUT / "issue-1488.otf") and not item["geometry_cases"]:
                sys.exit("Missing outline fixture coverage")
            if require_varc and not item["geometry_cases"]:
                sys.exit(f"Missing VARC outline coverage for {font}")
            if args.geometry_only:
                report["fonts"].append(item)
                continue
        if not args.metadata_only:
            item["hint_cases"] = item["hint_samples"] = 0
            for mode_name in ("native", "mono", "lcd", "lcd_v", "light"):
                if args.auto_only:
                    mode_name = "auto-" + mode_name
                elif args.dark_only:
                    mode_name = "dark-" + mode_name
                expected = probe("reference", mode_name, font)
                error = difference(expected, probe("candidate", mode_name, font))
                if error:
                    sys.exit(f"{font} hinting {mode_name}: {error}")
                if not expected:
                    break
                item["hint_cases"] += sum(line.startswith(b"case ") for line in expected)
                item["hint_samples"] += sum(len(line.split()[2]) // 2 for line in expected
                                             if line.startswith(b"row "))
            if font in (OUT / "outlines.ttf", OUT / "cubic.otf", OUT / "cid.otf", OUT / "matrix.otf", OUT / "issue-1488.otf") and not item["hint_cases"]:
                sys.exit("Missing bytecode fixture coverage")
            if require_varc and not item["hint_cases"]:
                sys.exit(f"Missing VARC hinting coverage for {font}")
            if args.hinting_only:
                report["fonts"].append(item)
                continue
        metadata = probe("reference", "metadata", font)
        error = difference(metadata, probe("candidate", "metadata", font))
        if error:
            sys.exit(f"{font} StatelessType metadata: {error}")
        item["mapped"] = sum(line.startswith(b"map ") for line in metadata)
        if args.metadata_only:
            report["fonts"].append(item)
            continue
        expected = probe("reference", "snapshot", font)
        actual = probe("candidate", "snapshot", font)
        error = difference(expected, actual)
        if error:
            sys.exit(f"{font}: {error}")
        if i == 0:
            negative_control(expected)
        cases = sum(line.startswith(b"case ") for line in expected)
        samples = sum(len(line.split()[2]) // 2 for line in expected if line.startswith(b"row "))
        if not cases or not samples:
            sys.exit(f"Empty comparison for {font}")
        print(f"{font.name}: {cases} cases, {samples} samples match")
        item.update({"cases": cases, "samples": samples,
                "snapshot_sha256": hashlib.sha256(b'\n'.join(expected)).hexdigest()})
        if args.bench and (font in args.fonts or (not args.fonts and i == 0)):
            item["ns_per_glyph"] = benchmark(font, args.bench_glyph)
        report["fonts"].append(item)
    if args.variations_only:
        tested = [f for f in report["fonts"] if f["variation_cases"]]
        cases = sum(f["variation_cases"] for f in tested)
        samples = sum(f["variation_samples"] for f in tested)
        print(f"Variable OpenType: {cases} cases, {samples} sample bytes on {len(tested)} files matched")
        path = OUT / "variations.json"
        path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print("Report:", path)
        return
    path = OUT / ("bench.json" if args.bench else "comparison.json")
    if args.metadata_only:
        print(f"StatelessType metadata matched on {len(report['fonts'])} files")
        path = OUT / "metadata.json"
    if not args.metadata_only and not args.hinting_only:
        tested = [f for f in report["fonts"] if f["geometry_cases"]]
        cases = sum(f["geometry_cases"] for f in tested)
        print(f"Native outlines: {cases} cases on {len(tested)} files matched, "
              f"{len(report['fonts']) - len(tested)} files outside supported outline formats")
    if args.geometry_only:
        path = OUT / "geometry.json"
    if not args.metadata_only and not args.geometry_only:
        tested = [f for f in report["fonts"] if f["hint_cases"]]
        cases = sum(f["hint_cases"] for f in tested)
        label = "Auto-hinting" if args.auto_only else "Darkening" if args.dark_only else "Native hinting"
        print(f"{label}: {cases} cases on {len(tested)} files matched, "
              f"{len(report['fonts']) - len(tested)} outside supported outline formats")
    if args.hinting_only:
        path = OUT / ("auto.json" if args.auto_only else "dark.json" if args.dark_only else "hinting.json")
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("Report:", path)


if __name__ == "__main__":
    main()
