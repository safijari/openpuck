#!/usr/bin/env python3
"""Build and run the native Xbox Series X|S (GIP) tests without the Arduino SDK."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def run(command):
    print("+", shlex.join(str(arg) for arg in command), flush=True)
    subprocess.run(command, check=True)


def main():
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    with tempfile.TemporaryDirectory(prefix="openpuck-gip-") as name:
        executable = Path(name) / "test-gip"
        run(cxx + ["-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                   "-fno-omit-frame-pointer", "-fsanitize=undefined",
                   "-fsanitize-undefined-trap-on-error",
                   "-I" + str(ROOT / "OpenPuck"),
                   str(ROOT / "tests" / "gip" / "test.cpp"),
                   "-o", str(executable)])
        run([str(executable)])
    print("PASS native GIP tests (UBSan trap)", flush=True)


if __name__ == "__main__":
    main()
