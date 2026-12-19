"""Build two isolated Release binaries without changing the working tree."""
import argparse
import io
import os
from pathlib import Path
import subprocess
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
directory = os.environ.get("STT_BASELINE_DIR", "baseline")
if not directory or directory in (".", "..") or Path(directory).name != directory:
    raise ValueError("STT_BASELINE_DIR must be a directory name under build")
OUT = ROOT / "build" / directory
PIN = "e907734096c3c0d4c6eff8774e71d28338d059b7"


def export_reference():
    # Use the pinned tree even when local engine sources have changed.
    dest = OUT / PIN
    archive = subprocess.check_output(
        ["git", "--git-dir=.git", "archive", "--format=zip", PIN],
        cwd=ROOT)
    with zipfile.ZipFile(io.BytesIO(archive)) as files:
        for entry in files.infolist():
            if entry.is_dir():
                continue
            path = dest / entry.filename
            data = files.read(entry)
            if not path.exists() or path.read_bytes() != data:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
    return dest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--brotli", action="store_true", help="require WOFF 2 in all three probes")
    args = parser.parse_args()
    pinned = export_reference()
    for name, source in [("reference", pinned), ("reference-fir", pinned), ("candidate", ROOT)]:
        build = OUT / name
        subprocess.run(["cmake", "-S", HERE, "-B", build,
                        f"-DPROBE_BROTLI={int(args.brotli)}",
                        f"-DSTT_FIR={int(name == 'reference-fir')}",
                        f"-DSTT_CANDIDATE={int(name == 'candidate')}",
                        "-DCMAKE_BUILD_TYPE=Release", f"-DENGINE_SOURCE={source}"],
                       check=True)
        subprocess.run(["cmake", "--build", build, "--config", "Release",
                        "--target", "probe", "--parallel", "4"], check=True)


if __name__ == "__main__":
    main()
