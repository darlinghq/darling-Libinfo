#!/usr/bin/env python3
# Copyright (C) 2027 Lubos Dolezel
"""Compile and run the test of the local directory node's reader with a host compiler, with sanitizers if it has them."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SANITIZERS = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cc", default="")
args = parser.parse_args()
compiler = args.cc or os.environ.get("CC_FOR_BUILD", "cc")

with tempfile.TemporaryDirectory(prefix="libinfo-dslocal-store-") as temporary:
    work = Path(temporary)
    (work / "probe.c").write_text("int main(void) { return 0; }\n")
    probe = subprocess.run([compiler, *SANITIZERS, str(work / "probe.c"), "-o", str(work / "probe")],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    flags = SANITIZERS if probe.returncode == 0 else []
    if not flags:
        print("the compiler has no sanitizers, running without them")
    subprocess.run([compiler, "-std=gnu99", "-g", "-O1", "-Wall", "-Wextra", "-Werror", *flags,
                    "-I" + str(ROOT / "lookup.subproj"), str(ROOT / "lookup.subproj/dslocal_store.c"),
                    str(ROOT / "tests/dslocal-store.c"), "-o", str(work / "test")], check=True)
    (work / "root").mkdir()
    raise SystemExit(subprocess.run([str(work / "test"), str(work / "root")], timeout=100).returncode)
