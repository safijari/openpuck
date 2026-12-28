#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = ["bleak>=0.22"]
# ///
"""xbox_probe -- dump everything an Xbox Wireless Controller puts on the air, as
a central, so the puck's BLE-central side can be built against ground truth.

Step 1 of the Xbox-over-BLE pairing work (docs/XBOXBT.md §6): before the puck
pairs with a real Xbox pad we need the controller's own answers to the questions
the public sources leave open -- the advertising payload, the GATT tree including
the Report Map (settles the report-ID question), the live input notification
stream decoded field by field (settles the 16-byte layout on real hardware), the
battery service, and which motors the 8-byte rumble report actually drives.

Run it with the controller in pairing mode (hold the pair button on top until
the Xbox logo flashes fast) -- or just powered on and not connected elsewhere.

    tools/xbox_probe.py                     # scan only, list candidates
    tools/xbox_probe.py --connect           # scan + connect + dump GATT + Report Map
    tools/xbox_probe.py --connect --seconds 8 --rumble both-loop
    tools/xbox_probe.py --connect --rumble left --json /tmp/xbox.json
    tools/xbox_probe.py --connect --reconnect   # one disconnect/reconnect cycle

Output goes to stdout and, with --json PATH, to a JSON file.

Notes:
- macOS never hands userspace the peer's real BD_ADDR; the "address" below is a
  per-host CoreBluetooth UUID. The controller uses a public address on the real
  air -- a sniffer (or the puck itself once it pairs) is how to see it.
- Pairing/encryption is handled by the OS Bluetooth stack (Just Works); this
  probe observes the result (input flowing? link staying up?) but cannot see the
  SMP exchange itself -- use a sniffer for that (docs/XBOXBT.md §7).
"""
from __future__ import annotations

import argparse
import asyncio
import json
import sys
import time

from bleak import BleakClient, BleakScanner

# ---- Xbox controller identification ----
# Microsoft company id, per the asukiaaa ESP32 library's raw mfg hex ("060000"
# normal / "0600030080" searching). Verify against the real advert here.
MS_COMPANY_ID = 0x0006
XBOX_NAME_HINT = "xbox"

# ---- standard HOGP / battery UUIDs ----
SVC_HID = "00001812-0000-1000-8000-00805f9b34fb"
SVC_BATTERY = "0000180f-0000-1000-8000-00805f9b34fb"
CHR_HID_INFO = "00002a4a-0000-1000-8000-00805f9b34fb"
CHR_REPORT_MAP = "00002a4b-0000-1000-8000-00805f9b34fb"
CHR_REPORT = "00002a4d-0000-1000-8000-00805f9b34fb"
CHR_BATTERY_LEVEL = "00002a19-0000-1000-8000-00805f9b34fb"

# Input report layout (fw 5.x unified descriptor; docs/XBOXBT.md §1).
DPAD_NAMES = {0: "", 1: "up", 2: "up+right", 3: "right", 4: "down+right",
              5: "down", 6: "down+left", 7: "left", 8: "up+left"}


def hexs(b: bytes) -> str:
    return " ".join(f"{x:02x}" for x in b)


def is_xbox(dev, adv) -> bool:
    if MS_COMPANY_ID in (adv.manufacturer_data or {}):
        return True
    name = (adv.local_name or dev.name or "").lower()
    if XBOX_NAME_HINT in name:
        return True
    return SVC_HID in (adv.service_uuids or [])


def describe_adv(dev, adv) -> dict:
    mfg = {f"0x{k:04x}": hexs(v)
           for k, v in (adv.manufacturer_data or {}).items()}
    return {
        "address": dev.address,
        "name": adv.local_name or dev.name,
        "rssi": adv.rssi,
        "tx_power": adv.tx_power,
        "service_uuids": list(adv.service_uuids or []),
        "service_data": {k: hexs(v) for k, v in (adv.service_data or {}).items()},
        "manufacturer_data": mfg,
        "is_xbox": is_xbox(dev, adv),
    }


def print_adv(info: dict) -> None:
    tag = "XBOX" if info["is_xbox"] else "other"
    print(f"\n[{tag}] {info['address']}  name={info['name']!r}  "
          f"rssi={info['rssi']}")
    for cid, data in info["manufacturer_data"].items():
        print(f"  mfg {cid}: {data}")
    for uuid, data in info["service_data"].items():
        print(f"  svc-data {uuid}: {data}")
    if info["service_uuids"]:
        print(f"  adv services: {', '.join(info['service_uuids'])}")
    if info["tx_power"] is not None:
        print(f"  tx_power: {info['tx_power']}")


async def scan(seconds: float, want_all: bool) -> list[dict]:
    print(f"[scan] listening {seconds:.0f}s ...", file=sys.stderr)
    found = await BleakScanner.discover(timeout=seconds, return_adv=True)
    out = []
    for dev, adv in found.values():
        info = describe_adv(dev, adv)
        if info["is_xbox"] or want_all:
            out.append(info)
    out.sort(key=lambda d: (not d["is_xbox"], -(d["rssi"] or -999)))
    return out


async def dump_gatt(client: BleakClient) -> dict:
    """Full service/characteristic/descriptor tree, reading everything readable."""
    tree = []
    for svc in client.services:
        srec = {"uuid": svc.uuid, "handle": svc.handle,
                "description": svc.description, "characteristics": []}
        print(f"\n  service {svc.uuid}  (handle {svc.handle})  {svc.description}")
        for ch in svc.characteristics:
            props = list(ch.properties)
            crec = {"uuid": ch.uuid, "handle": ch.handle, "properties": props,
                    "description": ch.description, "value": None,
                    "descriptors": []}
            print(f"    char {ch.uuid}  handle={ch.handle}  "
                  f"props={','.join(props)}")
            if "read" in props:
                try:
                    val = bytes(await client.read_gatt_char(ch))
                    crec["value"] = hexs(val)
                    if ch.uuid == CHR_REPORT_MAP:
                        print(f"      report map: {len(val)} bytes "
                              f"-> {hexs(val[:32])}...")
                        for r in parse_report_map(val):
                            print(f"      {r['type']} report: id="
                                  f"{r['id']}  {r['bytes']} payload bytes"
                                  f"{'' if r['id'] else ' (no ID byte)'}")
                    else:
                        printable = val.decode("utf-8", "replace").strip("\x00")
                        print(f"      value: {hexs(val)}   ascii={printable!r}")
                except Exception as ex:
                    crec["value"] = f"<read failed: {ex}>"
                    print(f"      value: <read failed: {ex}>")
            for d in ch.descriptors:
                drec = {"uuid": d.uuid, "handle": d.handle, "value": None}
                try:
                    dval = bytes(await client.read_gatt_descriptor(d.handle))
                    drec["value"] = hexs(dval)
                except Exception as ex:
                    drec["value"] = f"<read failed: {ex}>"
                print(f"      desc {d.uuid} handle={d.handle} "
                      f"value={drec['value']}")
                crec["descriptors"].append(drec)
            srec["characteristics"].append(crec)
        tree.append(srec)
    return {"services": tree}


def parse_report_map(desc: bytes) -> list[dict]:
    """Walk an HID report descriptor far enough to list every Report's id, type
    and payload byte length -- enough to settle the framing question (ID-less
    vs ID-prefixed, 16-byte input, 8-byte output) without a full parser.
    Global items carry Report Size/ID/Count; Main items (Input/Output/Feature)
    multiply the accumulated count by the size."""
    reports: dict[tuple[str, int], int] = {}
    order: list[tuple[str, int]] = []
    size_bits = 0
    rid = 0
    count = 0
    i = 0
    while i < len(desc):
        b = desc[i]
        nbytes = (0, 1, 2, 4)[b & 0x03]
        typ = (b >> 2) & 0x03
        tag = (b >> 4) & 0x0F
        val = (int.from_bytes(desc[i + 1:i + 1 + nbytes], "little")
               if nbytes else 0)
        i += 1 + nbytes
        if typ == 1:  # Global
            if tag == 0x07:
                size_bits = val  # Report Size (bits), 0x75
            elif tag == 0x08:
                rid = val  # Report ID, 0x85
            elif tag == 0x09:
                count = val  # Report Count, 0x95
        elif typ == 0 and tag in (0x08, 0x09, 0x0B):  # In/Out/Feature
            tname = {0x08: "Input", 0x09: "Output", 0x0B: "Feature"}[tag]
            key = (tname, rid)
            if key not in reports:
                reports[key] = 0
                order.append(key)
            reports[key] += count * size_bits
            count = 0
    out = []
    for key in order:
        bits = reports[key]
        out.append({"type": key[0], "id": key[1] or None,
                    "bytes": bits // 8,
                    "wire_bytes": bits // 8 + (1 if key[1] else 0)})
    return out


def decode_input(data: bytes) -> dict | None:
    """Decode the 16-byte fw 5.x input report; tolerate a possible 1-byte
    report-ID prefix (17 bytes) by decoding the tail."""
    off = 0
    id_prefixed = False
    if len(data) == 17:
        id_prefixed = True
        off = 1
    if len(data) - off < 16:
        return None
    r = data[off:]
    u16 = lambda o: r[o] | (r[o + 1] << 8)  # noqa: E731
    main = r[13]
    center = r[14]
    return {
        "id_prefixed": id_prefixed,
        "lx": u16(0) - 32768,
        "ly": u16(2) - 32768,
        "rx": u16(4) - 32768,
        "ry": u16(6) - 32768,
        "lt": u16(8) >> 2,
        "rt": u16(10) >> 2,
        "dpad": DPAD_NAMES.get(r[12], f"?{r[12]}"),
        "buttons": [n for n, bit in
                    (("A", 0x01), ("B", 0x02), ("X", 0x08), ("Y", 0x10),
                     ("LB", 0x40), ("RB", 0x80)) if main & bit],
        "center": [n for n, bit in
                   (("View", 0x04), ("Start", 0x08), ("Guide", 0x10),
                    ("L3", 0x20), ("R3", 0x40)) if center & bit],
        "share": bool(r[15] & 0x01),
    }


def find_hid_chars(client: BleakClient):
    """(notify_char, writable_char) under the HID service. The Report
    characteristic (0x2A4D) is preferred for input; any notify characteristic
    under 0x1812 is an acceptable fallback."""
    notify = None
    notify_fallback = None
    writable = None
    for svc in client.services:
        if svc.uuid != SVC_HID:
            continue
        for ch in svc.characteristics:
            props = list(ch.properties)
            if "notify" in props:
                if ch.uuid == CHR_REPORT:
                    notify = ch
                elif notify_fallback is None:
                    notify_fallback = ch
            if "write" in props or "write-without-response" in props:
                writable = ch
    return (notify or notify_fallback), writable


async def capture_reports(client: BleakClient, seconds: float) -> dict:
    """Subscribe to the HID Report characteristic and log decoded frames."""
    frames: list[dict] = []
    t0 = time.time()
    notify, _ = find_hid_chars(client)
    if notify is None:
        print("[notify] no notify characteristic under the HID service")
        return {"frames": [], "rate_hz": 0.0}

    last: dict | None = None

    def on_notify(_sender, data: bytearray):
        nonlocal last
        dec = decode_input(bytes(data))
        rec = {"t": round(time.time() - t0, 4), "hex": hexs(bytes(data))}
        if dec:
            rec["dec"] = dec
        frames.append(rec)
        # A one-line summary whenever anything actually moves, so a button
        # press or stick sweep is visible without reading hex.
        if dec and dec != last:
            parts = []
            if last:
                for k in ("lx", "ly", "rx", "ry", "lt", "rt"):
                    if dec[k] != last[k]:
                        parts.append(f"{k}={dec[k]}")
                if dec["dpad"] != last["dpad"]:
                    parts.append(f"dpad={dec['dpad'] or '-'}")
                for k in ("buttons", "center"):
                    gone = set(last[k]) - set(dec[k])
                    new = set(dec[k]) - set(last[k])
                    if gone:
                        parts.append(f"{k}-{'/'.join(sorted(gone))}")
                    if new:
                        parts.append(f"{k}+{'/'.join(sorted(new))}")
                if dec["share"] != last["share"]:
                    parts.append(f"share={dec['share']}")
            print(f"  {rec['t']:7.4f}  {' '.join(parts) or 'idle'}"
                  f"   [{rec['hex'][:23]}...]")
        last = dec

    print(f"\n[notify] subscribing to {notify.uuid} (handle {notify.handle})")
    await client.start_notify(notify, on_notify)
    print(f"[notify] capturing {seconds:.0f}s -- press buttons, sweep the "
          f"sticks, pull the triggers")
    await asyncio.sleep(seconds)
    try:
        await client.stop_notify(notify)
    except Exception:
        pass

    if not frames:
        print("[notify] NO frames received -- did the controller encrypt the "
              "link and drop us? (docs/XBOXBT.md §7)")
        return {"frames": [], "rate_hz": 0.0}

    span = frames[-1]["t"] - frames[0]["t"]
    rate = (len(frames) - 1) / span if span > 0 else 0.0
    lengths = sorted({len(f["hex"].split()) for f in frames})
    id_prefixed = any(f.get("dec", {}).get("id_prefixed") for f in frames)
    print(f"[notify] {len(frames)} frames, lengths={lengths}, ~{rate:.1f} Hz, "
          f"report-ID prefix={'YES (17B)' if id_prefixed else 'no (16B)'}")

    raw = [bytes.fromhex(f["hex"].replace(" ", "")) for f in frames]
    width = min(len(r) for r in raw)
    varying = [i for i in range(width) if len({r[i] for r in raw}) > 1]
    print(f"  bytes that change during capture: "
          f"{', '.join(f'0x{i:02x}' for i in varying)}")

    return {"frames": frames, "rate_hz": round(rate, 2), "lengths": lengths,
            "id_prefixed": id_prefixed, "varying_offsets": varying}


async def read_battery(client: BleakClient) -> dict | None:
    for svc in client.services:
        if svc.uuid != SVC_BATTERY:
            continue
        for ch in svc.characteristics:
            if ch.uuid == CHR_BATTERY_LEVEL and "read" in ch.properties:
                try:
                    val = bytes(await client.read_gatt_char(ch))
                    pct = val[0] if val else None
                    print(f"[battery] {pct}% (service {SVC_BATTERY})")
                    return {"percent": pct, "raw": hexs(val)}
                except Exception as ex:
                    print(f"[battery] read failed: {ex}")
                    return {"error": str(ex)}
    print("[battery] no battery service/characteristic found")
    return None


def rumble_report(lo: int, hi: int) -> bytes:
    """The 8-byte timed-effect form (docs/XBOXBT.md §1), same construction as
    xbox_hid.cpp: select bitfield, four power bytes, windows, repeats."""
    pl = min(100, (lo * 100 + 127) // 255)
    pr = min(100, (hi * 100 + 127) // 255)
    sel = 0
    out = bytearray(8)
    if pl:
        sel |= 0x08  # left
        out[1] = pl
    if pr:
        sel |= 0x04  # right
        out[2] = pr
    out[0] = sel
    out[5] = 25 if (pl or pr) else 0  # 250 ms window
    return bytes(out)


RUMBLE_MODES = {
    "left": (255, 0),
    "right": (0, 255),
    "both": (255, 255),
    "half": (128, 64),
    "stop": (0, 0),
}


async def rumble_test(client: BleakClient, mode: str, loop: bool,
                      seconds: float, id_prefix: int | None,
                      with_response: bool) -> dict:
    lo, hi = RUMBLE_MODES[mode]
    _, writable = find_hid_chars(client)
    if writable is None:
        print("[rumble] no writable characteristic under the HID service")
        return {"error": "no writable char"}
    body = rumble_report(lo, hi)
    payload = bytes([id_prefix]) + body if id_prefix is not None else body
    print(f"[rumble] mode={mode} payload={hexs(payload)} -> "
          f"{writable.uuid} (handle {writable.handle}, "
          f"{'with' if with_response else 'without'} response"
          f"{', ID prefix' if id_prefix is not None else ''})")
    t0 = time.time()
    n = 0
    try:
        while True:
            await client.write_gatt_char(writable, payload,
                                         response=with_response)
            n += 1
            if not loop or time.time() - t0 >= seconds:
                break
            await asyncio.sleep(0.3)
    except Exception as ex:
        print(f"[rumble] write failed: {ex}")
        return {"error": str(ex), "writes": n}
    if loop:
        print(f"[rumble] {n} writes over {seconds:.0f}s -- which motors "
              f"lit up? (left/right/shake/center?)")
    else:
        print("[rumble] one effect sent -- did it buzz? for how long? "
              "(if nothing: try --rumble-loop, a different mode, or an "
              "ID prefix)")
    return {"mode": mode, "writes": n, "payload": hexs(payload),
            "id_prefix": id_prefix, "with_response": with_response}


async def reconnect_cycle(address: str) -> dict:
    """One disconnect/reconnect cycle: does a (still bonded?) controller take
    the connection again, and how fast? Feeds docs/XBOXBT.md §7. Call after
    the probing client has disconnected."""
    await asyncio.sleep(3.0)  # give the controller time to re-advertise
    print("\n[reconnect] reconnecting ...")
    t0 = time.time()
    try:
        async with BleakClient(address, timeout=10.0) as c2:
            dt = time.time() - t0
            print(f"[reconnect] reconnected in {dt:.1f}s -- the controller "
                  f"accepts a fresh central connection "
                  f"{'immediately' if dt < 6 else 'slowly'}")
            return {"reconnected": True, "seconds": round(dt, 1)}
    except Exception as ex:
        dt = time.time() - t0
        print(f"[reconnect] FAILED after {dt:.1f}s: {ex}")
        return {"reconnected": False, "seconds": round(dt, 1),
                "error": str(ex)}


async def main() -> int:
    ap = argparse.ArgumentParser(description="Probe an Xbox Wireless "
                                             "Controller over BLE")
    ap.add_argument("--seconds", type=float, default=6.0,
                    help="notification capture window (default 6)")
    ap.add_argument("--scan-seconds", type=float, default=8.0)
    ap.add_argument("--connect", action="store_true",
                    help="connect to the first Xbox controller and dump it")
    ap.add_argument("--address", help="connect to this address, skip matching")
    ap.add_argument("--all", action="store_true",
                    help="list every advertiser, not just Xbox-looking ones")
    ap.add_argument("--rumble", choices=sorted(RUMBLE_MODES),
                    help="send a rumble effect during the capture")
    ap.add_argument("--rumble-loop", action="store_true",
                    help="re-send the rumble effect every 300 ms")
    ap.add_argument("--rumble-id", type=lambda x: int(x, 0), default=None,
                    help="prefix the rumble payload with this report-ID byte "
                         "(e.g. --rumble-id 0x01) to test ID-prefixed framing")
    ap.add_argument("--rumble-response", action="store_true",
                    help="write the rumble WITH response (default: without)")
    ap.add_argument("--reconnect", action="store_true",
                    help="after the capture, disconnect and reconnect once")
    ap.add_argument("--json", help="write the full dump to this file")
    args = ap.parse_args()

    report: dict = {"scan": [], "gatt": None, "capture": None,
                    "battery": None, "rumble": None, "reconnect": None}

    devices = await scan(args.scan_seconds, args.all)
    report["scan"] = devices
    if not devices:
        print("no advertisers matched. Is the controller in pairing mode "
              "(hold the pair button until the Xbox logo flashes fast)?")
        return 1
    for info in devices:
        print_adv(info)

    target = args.address
    if args.connect and not target:
        xb = [d for d in devices if d["is_xbox"]]
        if not xb:
            print("\nno Xbox controller found to connect to")
            return 1
        target = xb[0]["address"]

    if args.connect:
        print(f"\n[connect] {target}")
        async with BleakClient(target, timeout=15.0) as client:
            print(f"[connect] connected, mtu={client.mtu_size}")
            report["mtu"] = client.mtu_size
            report["gatt"] = await dump_gatt(client)
            report["battery"] = await read_battery(client)
            if args.rumble:
                report["rumble"] = await rumble_test(
                    client, args.rumble, args.rumble_loop, args.seconds,
                    args.rumble_id, args.rumble_response)
            report["capture"] = await capture_reports(client, args.seconds)
        if args.reconnect:
            report["reconnect"] = await reconnect_cycle(target)

    if args.json:
        with open(args.json, "w") as fh:
            json.dump(report, fh, indent=2)
        print(f"\n[json] wrote {args.json}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main()))
    except KeyboardInterrupt:
        sys.exit(130)