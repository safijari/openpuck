#!/usr/bin/env python3
"""Host-side tests for the Xbox controllers over BLE (docs/XBOXBT.md).

Builds the production sources with UndefinedBehaviorSanitizer and runs
tests/xboxbt/*: report formats, pairing crypto, USB player order, and the whole
link against simulated controllers on the loopback Link Layer. No Arduino SDK
needed.
"""

from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
OPENPUCK_DIR = ROOT / "OpenPuck"
LIB_DIR = OPENPUCK_DIR / "src" / "libjoycon2"
TEST_DIR = ROOT / "tests" / "xboxbt"

SANITIZE = ["-O2", "-g", "-fsanitize=undefined", "-fno-sanitize-recover=all",
            "-fno-omit-frame-pointer"]
C_FLAGS = ["-std=c99", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
           "-DJC2_CRYPTO_SOFT_ONLY=1", f"-I{LIB_DIR}"]
# The LL delta links against the loopback backend, so it needs the whole
# vendored stack compiled as a host build (same flags as test-ble-console).
C_FLAGS_LL = ["-std=c99", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
              "-DJC2_HOST_TEST=1", f"-I{LIB_DIR}"]
CPP_FLAGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{OPENPUCK_DIR}",
             f"-I{LIB_DIR}"]
# OPK_HOST_TEST: bonds kept in memory, injected time, no USB.
CPP_FLAGS_LL = ["-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-DOPK_HOST_TEST=1", "-DJC2_HOST_TEST=1",
                f"-I{OPENPUCK_DIR}", f"-I{LIB_DIR}"]


def run(cmd):
    res = subprocess.run(cmd, text=True, capture_output=True, check=False)
    if res.returncode != 0:
        print(f"FAIL: {' '.join(map(str, cmd))}", file=sys.stderr)
        print(res.stdout, file=sys.stderr)
        print(res.stderr, file=sys.stderr)
        sys.exit(res.returncode or 1)
    return res.stdout


def build_and_run(td, name, c_sources, cpp_sources, c_flags=C_FLAGS,
                  cpp_flags=CPP_FLAGS):
    objs = []
    for src in c_sources:
        obj = td / f"{name}.{src.stem}.c.o"
        run(["cc", *c_flags, *SANITIZE, "-c", str(src), "-o", str(obj)])
        objs.append(obj)
    for src in cpp_sources:
        obj = td / f"{name}.{src.stem}.cpp.o"
        run(["c++", *cpp_flags, *SANITIZE, "-c", str(src), "-o", str(obj)])
        objs.append(obj)
    exe = td / name
    run(["c++", "-fsanitize=undefined", *map(str, objs), "-o", str(exe)])
    print(run([str(exe)]).strip())


def main():
    with tempfile.TemporaryDirectory(prefix="opk-xboxbt-test-") as td:
        tmp = Path(td)
        build_and_run(tmp, "test_xbox_hid", [],
                      [OPENPUCK_DIR / "xbox_hid.cpp",
                       TEST_DIR / "test_xbox_hid.cpp"])
        build_and_run(tmp, "test_xbox_smp", [LIB_DIR / "jc2_crypto.c"],
                      [OPENPUCK_DIR / "xbox_smp.cpp",
                       TEST_DIR / "test_xbox_smp.cpp"])
        build_and_run(tmp, "test_usb_order", [],
                      [OPENPUCK_DIR / "usb_mount.cpp",
                       TEST_DIR / "test_usb_order.cpp"],
                      cpp_flags=[*CPP_FLAGS, f"-I{TEST_DIR / 'stubs'}"])
        build_and_run(
            tmp, "test_xbox_link", sorted(LIB_DIR.glob("*.c")),
            [OPENPUCK_DIR / "xbox_link.cpp", OPENPUCK_DIR / "xbox_hid.cpp",
             OPENPUCK_DIR / "xbox_smp.cpp", OPENPUCK_DIR / "xbox_gatt.cpp",
             TEST_DIR / "test_xbox_link.cpp"],
            c_flags=C_FLAGS_LL, cpp_flags=CPP_FLAGS_LL)


if __name__ == "__main__":
    main()