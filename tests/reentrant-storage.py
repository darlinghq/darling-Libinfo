#!/usr/bin/env python3
"""Compile and test the account-copy routines with a host compiler."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, default=ROOT / "lookup.subproj/libinfo.c")
parser.add_argument("--cc", default="")
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
source = args.source.read_text()
start = source.index("static int\ncopy_user_r(")
end = source.index("\nLIBINFO_EXPORT\nint\ngetgrnam_r(", start)
with tempfile.TemporaryDirectory(prefix="libinfo-reentrant-storage-") as temporary:
    work = Path(temporary)
    (work / "account-copy.inc").write_text(source[start:end])
    command = [args.cc or os.environ.get("CC_FOR_BUILD", "cc"), "-std=c11", "-O2", "-DNDEBUG",
               "-Wall", "-Wextra", "-Werror", "-I" + str(work), "-iquote", str(ROOT / "lookup.subproj")]
    if args.sanitize:
        command += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    subprocess.run([*command, str(ROOT / "tests/reentrant-storage.c"), "-o", str(work / "test")], check=True)
    raise SystemExit(subprocess.run([str(work / "test")], timeout=30).returncode)
