#!/usr/bin/env python3
"""SeriousPuck UART helper for a USB-UART adapter (CH340, CP2102, FTDI...) at 3.3 V.

  sniff  PORT  print the frames on one wire: adapter RX on nRF D3 (nRF -> RP2040) or on RP2040 D2
               (RP2040 -> nRF), GND to GND
  bridge PORT  talk to the RP2040 bridge alone (no nRF on top): adapter TX -> RP2040 D3, adapter
               RX <- RP2040 D2, GND. Asks for its status every second and prints everything it
               sends (HostStatus, keyboard, mouse, Xbox pad packets)

Protocol: SeriousPuck/README.md (COBS frames, CRC-16/CCITT-FALSE, 1 Mbaud 8N1). Needs pyserial.
"""
import argparse
import struct
import sys
import time

BAUD = 1_000_000
VERSION = 1
GIP_TO_PAD, GIP_FROM_PAD, HOST_STATUS, KEYBOARD, MOUSE, COMMAND = 16, 17, 18, 19, 20, 21
HOST_FLAGS = ["pad", "pad-ready", "keyboard", "mouse"]


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def cobs_encode(data: bytes) -> bytes:
    out, block = bytearray(), bytearray()
    for b in data:
        if b == 0:
            out += bytes([len(block) + 1]) + block
            block.clear()
        else:
            block.append(b)
            if len(block) == 254:
                out += bytes([255]) + block
                block.clear()
    out += bytes([len(block) + 1]) + block
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out, i = bytearray(), 0
    while i < len(data):
        code = data[i]
        if code == 0 or i + code > len(data) + 1:
            raise ValueError("bad COBS")
        out += data[i + 1:i + code]
        i += code
        if code < 255 and i < len(data):
            out.append(0)
    return bytes(out)


def frame(msg_type: int, seq: int, payload: bytes) -> bytes:
    raw = struct.pack("<BBHH", VERSION, msg_type, seq & 0xFFFF, len(payload)) + payload
    raw += struct.pack("<H", crc16(raw))
    return cobs_encode(raw) + b"\x00"


def parse(raw: bytes):
    if len(raw) < 8 or crc16(raw[:-2]) != struct.unpack("<H", raw[-2:])[0]:
        return None
    version, msg_type, seq, size = struct.unpack("<BBHH", raw[:6])
    payload = raw[6:-2]
    if version != VERSION or size != len(payload):
        return None
    return msg_type, seq, payload


def describe(msg_type, seq, payload, frames, bad):
    if msg_type == HOST_STATUS:
        flags, vid, pid = struct.unpack("<BHH", payload[:5])
        # byte 5: link revision (absent from revision 0 bridges)
        rev = payload[5] if len(payload) > 5 else 0
        names = [n for i, n in enumerate(HOST_FLAGS) if flags >> i & 1]
        return (f"host seq={seq} {'+'.join(names) or 'nothing'} pad={vid:04x}:{pid:04x} "
                f"rev={rev} frames={frames} bad={bad}")
    if msg_type == KEYBOARD:
        return f"keyboard seq={seq} mods=0x{payload[0]:02x} keys={list(payload[1:])}"
    if msg_type == MOUSE:
        buttons, dx, dy, wheel = struct.unpack("<Bhhb", payload)
        return f"mouse seq={seq} buttons=0x{buttons:02x} dx={dx} dy={dy} wheel={wheel}"
    if msg_type in (GIP_TO_PAD, GIP_FROM_PAD):
        arrow = "-> pad" if msg_type == GIP_TO_PAD else "<- pad"
        return f"gip {arrow} seq={seq} {payload.hex(' ')}"
    if msg_type == COMMAND:
        return f"command seq={seq} {payload[0]}"
    return f"type {msg_type} seq={seq} {payload.hex(' ')}"


def read_frames(s, state):
    state["buf"] += s.read(4096)
    while b"\x00" in state["buf"]:
        chunk, _, rest = bytes(state["buf"]).partition(b"\x00")
        state["buf"] = bytearray(rest)
        try:
            p = parse(cobs_decode(chunk))
        except ValueError:
            p = None
        if p is None:
            state["bad"] += 1
            continue
        state["frames"] += 1
        yield p


def sniff(port, hello=False):
    import serial
    s = serial.Serial(port, BAUD, timeout=0.1)
    state = {"buf": bytearray(), "frames": 0, "bad": 0}
    last_mouse, last_hello, seq = 0.0, 0.0, 0
    while True:
        if hello and time.monotonic() - last_hello > 1:
            last_hello = time.monotonic()
            s.write(frame(COMMAND, seq, bytes([1])))  # BridgeCommand::Hello
            seq += 1
        for msg_type, fseq, payload in read_frames(s, state):
            if msg_type == MOUSE:  # up to 1000 per second: print a few
                if time.monotonic() - last_mouse < 0.2:
                    continue
                last_mouse = time.monotonic()
            print(describe(msg_type, fseq, payload, state["frames"], state["bad"]), flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("command", choices=["sniff", "bridge", "selftest"])
    ap.add_argument("port", nargs="?")
    a = ap.parse_args()
    if a.command == "selftest":
        f = frame(HOST_STATUS, 7, struct.pack("<BHHB", 3, 0x045E, 0x0B12, 1))
        parsed = parse(cobs_decode(f[:-1]))
        assert parsed is not None
        print(describe(*parsed, 1, 0), file=sys.stderr)
        sys.stdout.buffer.write(f)
        return
    if not a.port:
        ap.error("port required, e.g. /dev/ttyUSB0")
    sniff(a.port, hello=a.command == "bridge")


if __name__ == "__main__":
    main()
