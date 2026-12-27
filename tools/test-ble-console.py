#!/usr/bin/env python3
"""Host-side tests for the BLE config console's GATT server.

Builds OpenPuck/ble_console_gatt.cpp against the vendored libjoycon2 Link Layer
(its loopback port stands in for the radio) under UndefinedBehaviorSanitizer and
runs tests/bleconsole/test_ble_console_gatt.cpp. No Arduino SDK needed.
"""

from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
OPENPUCK_DIR = ROOT / "OpenPuck"
LIB_DIR = OPENPUCK_DIR / "src" / "libjoycon2"
TEST_SRC = ROOT / "tests" / "bleconsole" / "test_ble_console_gatt.cpp"

SANITIZE = ["-O2", "-g", "-fsanitize=undefined", "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer"]
C_FLAGS = ["-std=c99", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
           "-DJC2_HOST_TEST=1", f"-I{LIB_DIR}"]
# No -DNDEBUG: the tests are assert-based.
CPP_FLAGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-DOPK_HOST_TEST=1",
             "-DJC2_HOST_TEST=1", f"-I{OPENPUCK_DIR}"]


def run(cmd):
    res = subprocess.run(cmd, text=True, capture_output=True, check=False)
    if res.returncode != 0:
        print(f"FAIL: {' '.join(map(str, cmd))}", file=sys.stderr)
        print(res.stdout, file=sys.stderr)
        print(res.stderr, file=sys.stderr)
        sys.exit(res.returncode or 1)
    return res.stdout


def main():
    with tempfile.TemporaryDirectory(prefix="opk-blecon-test-") as td:
        tmp = Path(td)
        objs = []
        for src in sorted(LIB_DIR.glob("*.c")):
            obj = tmp / f"{src.stem}.c.o"
            run(["cc", *C_FLAGS, *SANITIZE, "-c", str(src), "-o", str(obj)])
            objs.append(obj)
        for src in (OPENPUCK_DIR / "ble_console_gatt.cpp", TEST_SRC):
            obj = tmp / f"{src.stem}.cpp.o"
            run(["c++", *CPP_FLAGS, *SANITIZE, "-c", str(src), "-o", str(obj)])
            objs.append(obj)
        exe = tmp / "test_ble_console_gatt"
        run(["c++", "-fsanitize=undefined", *map(str, objs), "-o", str(exe)])
        print(run([str(exe)]).strip())


if __name__ == "__main__":
    main()
