#!/usr/bin/env python3
"""Writes the build stamp into an XS image (OpenPuck/src/seriouspuck/build_stamp.cpp).

  xs-stamp.py stamp IN.uf2 OUT.uf2 [--source TEXT PATH...]
  xs-stamp.py show IMAGE.uf2

The id says whether two images are the same firmware. It is the hash of the
image itself, or with --source of the listed files and TEXT: the nRF52840 image
contains the commit it was built from and would differ after every commit.
An id that OUT already has keeps its time, so rebuilding does not make a board
look out of date.
"""

import hashlib
import struct
import subprocess
import sys
import time
from pathlib import Path

MAGIC = b"XSSTAMP1"


def blocks(uf2):
    for o in range(0, len(uf2), 512):
        yield o, *struct.unpack_from("<II", uf2, o + 12)


def slot(uf2):
    """File offsets of the 8 stamp bytes; they may span two blocks."""
    data, where = bytearray(), []
    for o, _, size in sorted(blocks(uf2), key=lambda b: b[1]):
        data += uf2[o + 32 : o + 32 + size]
        where += range(o + 32, o + 32 + size)
    at = data.find(MAGIC)
    if at < 0 or data.find(MAGIC, at + 1) >= 0:
        raise ValueError("the image has no build stamp, or more than one")
    return where[at + len(MAGIC) : at + len(MAGIC) + 8]


def read(uf2):
    return struct.unpack("<II", bytes(uf2[i] for i in slot(uf2)))


def source_hash(text, paths):
    names = subprocess.run(
        ["git", "ls-files", "-z", "-co", "--exclude-standard", "--", *paths],
        check=True,
        capture_output=True,
    ).stdout.split(b"\0")
    h = hashlib.sha256(text.encode())
    for name in sorted(set(names) - {b""}):
        path = Path(name.decode())
        if path.is_file():
            h.update(name + b"\0" + hashlib.sha256(path.read_bytes()).digest())
    return h


def main():
    if sys.argv[1:2] == ["show"] and len(sys.argv) == 3:
        print("%08x %d" % read(Path(sys.argv[2]).read_bytes()))
        return
    if sys.argv[1:2] != ["stamp"] or len(sys.argv) < 4:
        sys.exit(__doc__)
    uf2, out, rest = bytearray(Path(sys.argv[2]).read_bytes()), Path(sys.argv[3]), sys.argv[4:]
    if rest:
        h = source_hash(rest[1], rest[2:])
    else:
        h = hashlib.sha256(uf2)
    build = int.from_bytes(h.digest()[:4], "little") or 1
    when = int(time.time())
    if out.exists():
        try:
            old = read(out.read_bytes())
        except ValueError:
            old = (0, 0)
        if old[0] == build:
            when = old[1]
    for i, b in zip(slot(uf2), struct.pack("<II", build, when)):
        uf2[i] = b
    out.write_bytes(uf2)
    print("%s: build %08x" % (out, build))


main()
