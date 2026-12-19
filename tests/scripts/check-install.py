"""Verify a shared STT install with the native compiler and symbol tools."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

prefix = Path(sys.argv[1]).resolve()
header = prefix / "include" / "statelesstype.h"
expected = set(re.findall(r"^STT_API .*?\b(stt_\w+)\(", header.read_text(), re.M))
lib = prefix / "lib"
windows = sys.platform == "win32"
if windows:
    dll = prefix / "bin" / "statelesstype.dll"
    output = subprocess.check_output(["dumpbin", "/exports", dll], text=True)
    symbols = re.findall(r"^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)", output, re.M)
elif sys.platform == "darwin":
    output = subprocess.check_output(["nm", "-gUj", lib / "libstatelesstype.dylib"], text=True)
    symbols = [name[1:] for name in output.split() if name.startswith("_")]
else:
    output = subprocess.check_output(["nm", "-D", "--defined-only", lib / "libstatelesstype.so"], text=True)
    symbols = [line.split()[-1] for line in output.splitlines() if line.strip()]

actual = set(symbols)
if not expected or actual != expected:
    sys.exit(f"Missing exports {sorted(expected-actual)}, unexpected {sorted(actual-expected)}")

with tempfile.TemporaryDirectory() as tmp:
    for suffix in ("c", "cpp"):
        source = Path(tmp) / ("consumer." + suffix)
        source.write_text("""#include <statelesstype.h>
int main(void) {
    stt_bytes empty = {0, 0};
    stt_layout layout;
    stt_face_destroy(NULL);
    return stt_face_layout(empty, 0, &layout) == STT_OK;
}
""")
        if windows:
            exe = Path(tmp) / "consumer.exe"
            subprocess.run(["cl", "/nologo", f"/I{header.parent}", source,
                            lib / "statelesstype.lib", f"/Fe{exe}"], cwd=tmp, check=True)
            subprocess.run([exe], env=dict(os.environ, PATH=str(dll.parent) + ";" + os.environ["PATH"]),
                           check=True)
        else:
            exe = Path(tmp) / "consumer"
            compiler = ["cc", "-std=c99"] if suffix == "c" else ["c++", "-std=c++11"]
            subprocess.run([*compiler, "-I", header.parent, source, "-L", lib,
                            "-lstatelesstype", f"-Wl,-rpath,{lib}", "-o", exe], check=True)
            subprocess.run([exe], check=True)
print(f"Verified {len(expected)} exports and C / C++ consumers")
