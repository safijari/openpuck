#!/usr/bin/env python3
"""Build and run the native firmware tests without the Arduino SDK."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "tests" / "host"
FIRMWARE = ROOT / "OpenPuck"
DONGLE = ROOT / "ReversePuckFirmware"
FLASH_STORE = ROOT / "libraries" / "FlashStore" / "src"

# Production sources under test, compiled unmodified. host.cpp stands in for
# everything else they link against.
SOURCES = (
    "bonds.cpp",
    "config.cpp",
    "gamepad_util.cpp",
    "haptics.cpp",
    "lizard_map.cpp",
    "mode_dinput.cpp",
    "mode_hidgyro.cpp",
    "mode_lizard.cpp",
    "mode_ps3.cpp",
    "mode_ps5.cpp",
    "mode_sinput.cpp",
    "mode_switch_hori.cpp",
    "mode_switch_pro.cpp",
    "mode_xbox_og.cpp",
    "puck_hid.cpp",
    "triton.cpp",
    "usb_mount.cpp",
    "usb_tx.cpp",
    "webusb_config.cpp",
)

# A hung test would otherwise stall CI until the job limit.
TEST_TIMEOUT_S = 30


def compile_all(cxx, flags, build):
    sources = [FIRMWARE / name for name in SOURCES]
    sources += [DONGLE / "ctrl_bonds.cpp", FLASH_STORE / "flash_store.cpp"]
    sources += sorted(TESTS.glob("*.cpp"))

    def compile_one(source):
        obj = build / (source.name + ".o")
        command = cxx + ["-std=c++17"] + flags + [
            "-I" + str(TESTS / "stubs"), "-I" + str(TESTS),
            "-I" + str(FIRMWARE), "-I" + str(FLASH_STORE),
            "-c", str(source), "-o", str(obj)]
        result = subprocess.run(command, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True)
        return source, obj, result

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        results = list(pool.map(compile_one, sources))
    failed = False
    for source, _, result in results:
        if result.stdout:
            print(result.stdout, end="", file=sys.stderr)
        if result.returncode:
            print(f"FAIL compile {source.relative_to(ROOT)}", file=sys.stderr)
            failed = True
    if failed:
        raise SystemExit(1)
    return [str(obj) for _, obj, _ in results]


def run_test(executable, name):
    try:
        result = subprocess.run([str(executable), name], text=True,
                                stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT,
                                timeout=TEST_TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return f"timed out after {TEST_TIMEOUT_S}s\n"
    if result.returncode == 0:
        return None
    output = result.stdout
    if result.returncode < 0:
        output += (f"killed by signal {-result.returncode} "
                   "(undefined behavior traps)\n")
    return output or f"exit status {result.returncode}\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("filter", nargs="?", default="",
                        help="only run tests whose name contains this")
    parser.add_argument("--asan", action="store_true",
                        help="also enable AddressSanitizer (requires host runtime)")
    args = parser.parse_args()

    cxx = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-O1", "-g", "-Wall", "-Wextra", "-Werror",
             "-fno-omit-frame-pointer", "-fsanitize=undefined",
             "-fsanitize-undefined-trap-on-error"]
    if args.asan:
        flags.append("-fsanitize=address")
    with tempfile.TemporaryDirectory(prefix="openpuck-host-") as directory:
        build = Path(directory)
        objects = compile_all(cxx, flags, build)
        executable = build / "test-host"
        subprocess.run(cxx + flags + objects + ["-o", str(executable)],
                       check=True)
        names = subprocess.check_output([str(executable), "--list"],
                                        text=True).split()
        names = [name for name in names if args.filter in name]
        if not names:
            raise SystemExit(f"no test matches {args.filter!r}")
        failures = 0
        for name in names:
            error = run_test(executable, name)
            print(("FAIL " if error else "PASS ") + name, flush=True)
            if error:
                print(error, end="", flush=True)
                failures += 1
    print(f"{len(names) - failures}/{len(names)} native tests passed")
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
