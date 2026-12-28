# Xbox controllers over Bluetooth LE

The puck connects to up to two real Xbox Wireless Controllers as a BLE central and
feeds them into the same per-slot input path as a Steam Controller. Every USB mode
then maps them with the remapping it already has. Pairing, order and disconnects are
handled from the panel, over USB or over the BLE console.

**Status:** two real controllers (product id 0x0B13) pair, connect together and show up
as controllers in Steam mode; one was seen to reconnect with its stored key after a puck
restart. The protocol logic is covered by host tests against simulated controllers
(`tests/xboxbt/`). §7 lists what has not been checked on hardware.

Supported: controllers that speak Bluetooth **LE** — Series X|S, and One S / Elite
Series 2 with firmware 5.x. Older firmware uses classic Bluetooth, which the nRF52840
radio cannot do.

Sources: the xpadneo driver documentation, the asukiaaa ESP32 libraries (a working
central on a microcontroller), the Bluetooth Core Specification, and one probe run
against a real pad (§6).

## 1. What the controller does

**Advertising.** Manufacturer data only, company id `0x0006` (Microsoft): payload
`00 00` when switched on, `03 00 80` in pairing mode. No service UUIDs; the name is in
the scan response. The address is public and stable. `03 00 80` is Microsoft's Swift
Pair beacon, so mice and keyboards send it too; the puck tells them apart after
connecting (§3).

**GATT.** Standard HID over GATT, `ATT_MTU` 23, handles found by discovery. Reports are
identified by their Report Reference descriptor (`0x2908`): input report 1, output
report 3. Values carry no report-id byte. Battery is `0x180F`/`0x2A19`, in percent.

**Input report 1** — 16 bytes, little-endian:

| Offset | Field |
|---|---|
| 0, 2 | left stick X, Y: u16, centre 0x8000, 0 = left / **up** |
| 4, 6 | right stick X, Y |
| 8, 10 | left, right trigger: u16, 0..0x3FF |
| 12 | d-pad: 0 none, 1 up, then clockwise to 8 up-left |
| 13 | bit0 A, 1 B, 3 X, 4 Y, 6 LB, 7 RB |
| 14 | bit2 View, 3 Menu, 4 Xbox, 5 L3, 6 R3 |
| 15 | bit0 Share |

HID's Y axis points down and `PuckInput`'s points up, so the decoder flips it.

**Output report 3** — 8 bytes:

| Offset | Field |
|---|---|
| 0 | motor enable: bit0 weak, 1 strong, 2 right trigger, 3 left trigger |
| 1, 2 | left, right trigger motor, 0..100 |
| 3, 4 | strong (left grip), weak (right grip) motor, 0..100 |
| 5 | on time, 10 ms units |
| 6 | off time, 10 ms units |
| 7 | repeats |

A motor whose enable bit is clear ignores the report, so a stop has to set the bits of
the motors it stops.

**Security.** The controller only sends input over an encrypted link, and keeps the bond
only when the key distribution completes, identity keys included. The puck pairs with
LE Legacy "Just Works". The controller keeps a bond for one host: pairing it elsewhere
makes it forget the puck.

## 2. Mapping

| Xbox | `PuckInput` |
|---|---|
| A B X Y, LB RB, L3 R3, d-pad | same names |
| LT RT | `lt`/`rt` 0..255, plus `TB_L2`/`TB_R2` at 0xF0 and above |
| View, Menu | `TB_VIEW`/`TB_MENU` as the modes expect them (the names in `triton.h` are swapped) |
| Xbox button | `TB_STEAM`, including its short-press host wake |
| Share | not mapped: the nearest target, `TB_QAM`, has wake and remap side effects |
| — | trackpads zero; accelerometer reads 1 g at rest, gyro zero |

The decoder never sets the back-button bits, so a pad cannot trigger a mode switch.

Steam and Lizard mode consume the raw `0x45` report, so the link builds one from the
decoded input. Steam sees a Steam Controller: `puck_hid` answers its feature reports in
the pad's place, with a serial number derived from the pad's address.

## 3. Modules

| File | Role |
|---|---|
| `xbox_hid` | report decode / rumble encode / `0x45` synthesis, pure |
| `xbox_smp` | pairing state machine and key distribution, pure |
| `xbox_gatt` | HID-over-GATT client, pure |
| `xbox_link` | per-pad state machine, bonds, slots, panel actions |
| `src/libjoycon2` | Link Layer central role (NOTICE.md item 4) |

**Pairing.** The scan accepts the first device sending the pairing beacon, connects,
pairs, encrypts, stores the keys and discovers the reports. A device without input
report 1 *and* output report 3 is dropped, remembered for the rest of the scan, and the
scan goes on. A controller the puck already knows is paired again in place, even with
both positions taken.

**Reconnect.** The puck scans whenever a paired pad is missing and auto-reconnect is on.
A known pad that sends the *pairing* beacon is left alone: its owner is moving it to
another host.

**Disconnect** (panel, Steam's "turn off controller", host suspend) puts the pad on
hold until it has been silent for 10 s. A pad has no power-off command over BLE; it
keeps advertising for a while, and would be back at once otherwise.

## 4. Slots and order

A paired pad owns one of the four controller slots, marked `Slot.ble`. `rf_link` skips
such slots and `bonds.bin` stores them as empty. Keys and the slot number are in
`/xbt_bonds.bin`. They are not part of the panel's backup file, since a pad's key is
bound to the address of this puck.

The pads' player order is the order of their slots, whichever is switched on first:
`computeOrder()` in `usb_mount` sorts the pads among the USB positions that pads
occupy. Swap exchanges the two slots in place, without a USB re-enumeration.

When a backup restores a Steam Controller into a slot a pad holds, the pad moves to a
free slot at the next boot and the two pads keep their relative order. With no slot
left, the pad stays paired but inactive, and the panel says so.

## 5. Sharing the radio

One radio serves the BLE console (peripheral, links 0–1), the pads (central, links 2–3)
and the Steam Controllers' own protocol. The Link Layer schedules all its links in one
timeline; `rf_link` polls in the gaps between them.

- Interval 10 ms, latency 0, supervision timeout 4 s, matching the controller's 100 Hz
  protocol. The two pads' events are placed 1.4 ms apart so that they never collide.
- L2CAP requests from the pad for other parameters are refused, which would break that
  spacing.
- The CONNECT_IND answers an advert after 150 µs and is sent from the radio interrupt.
- The console link comes and goes without affecting the pads, and they stay up during a
  Switch console wake. Only Joy-Con 2 mode keeps the radio to itself.
- Steam Controllers get fewer polls while pads are connected or searched for. Turning
  auto-reconnect off gives that time back when no pad is in use.

## 6. Panel interface

Status blob v26, payload offsets (the firmware's frame index is 2 higher): 200 flags
(bit0 auto-reconnect, bit1 blocked), 201 pairing state, 202 pairing error, 203 seconds
left, then 14 bytes per pad from 204:
state, error, slot, battery, interval (1.25 ms), address (6), product id (2), reserved.
The enums are in `xbox_link.h`; `web/src/lib/protocol/xbox.ts` mirrors them.

Field 106 is an action: 1 pair, 2 cancel, 3 swap, and per pad *n*: `0x1n` unpair,
`0x2n` identify, `0x3n` disconnect, `0x4n` connect. Field 107 is auto-reconnect.

`?fixture=xbox` on the panel URL shows the card without hardware.

`tools/xbox_probe.py` reads a controller from a computer. On macOS, a pad that the
system itself has paired hides its HID service from the probe. One run (firmware 5.23,
product id 0x0B13) confirmed the advert, the public address, `ATT_MTU` 23 and the
battery service, and showed that the pad stops advertising once bonded elsewhere.

## 7. To confirm on a real controller

1. Rumble: *Identify* should be felt in both grips.
2. Player order after switching the controllers on in the opposite order, and Swap.
3. Pairing and playing while the panel is connected over Bluetooth.
4. Steam Controller poll rate with one and with two pads connected.
5. The USB modes other than Steam mode.
6. How long a pad advertises after a disconnect; the 10 s hold assumes a gap shorter
   than that between adverts.
