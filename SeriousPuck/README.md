# SeriousPuck XS: Steam Controller on an Xbox Series X|S

A wired Xbox One / Series controller mode for OpenPuck (`MODE_XBONE`, 15) on a Seeed XIAO
nRF52840, plus a XIAO RP2040 that answers the console's authentication with a real Xbox
controller.

```
Steam Controller ~~2.4 GHz~~> XIAO nRF52840 (OpenPuck) --USB-C--> Xbox console
                                     |  UART 1 Mbaud (D6/D7)
                              XIAO RP2040 (USB host bridge) --USB-C (OTG)--> original Xbox pad (auth)
```

- **nRF52840**: the controller the console sees (GIP protocol). Output = Steam Controller (gyro aim,
  trackpads) + the real pad, combined. Console rumble goes to the Steam Controller,
  the trigger motors as tones on the trackpads.
- **RP2040**: only a USB host. It starts the original pad so the pad can answer the console's
  authentication (relayed unchanged over the UART).

The GIP device and host logic follows GP2040-CE's Xbox One driver and its raw auth relay (MIT;
`xgip_protocol.*` is GP2040-CE's code; licence and attribution in
[`OpenPuck/src/seriouspuck/NOTICE.md`](../OpenPuck/src/seriouspuck/NOTICE.md)). Status: builds, host tests pass; not tested on a console yet.
The auth relay was tested on an Xbox Series with a GP2040-CE prototype.

## Files

| Path | What it is |
| --- | --- |
| `OpenPuck/mode_xbone.{h,cpp}` | `MODE_XBONE`: USB identity `0E6F:02A4`, one vendor interface FF/47/D0, input mixing, rumble, MS OS descriptor `XGIP10` (Windows loads its Xbox driver, handy for testing on a PC) |
| `OpenPuck/xs_config.{h,cpp}` | settings of the mode, persisted in `/xs.bin`, edited over WebUSB (opcodes `0x26..0x28`, reply `0xAE`) |
| `OpenPuck/seriouspuck_link.{h,cpp}` | UART link to the bridge (UARTE1, EasyDMA ring, TIMER1 + PPI 5 count received bytes) |
| `OpenPuck/src/seriouspuck/` | portable code shared with the bridge and the tests: UART protocol, Steam Controller mapper, settings, GIP device and host |
| `SeriousPuck/bridge/` | RP2040 USB host bridge (pico-sdk + TinyUSB) |
| `tests/seriouspuck/` | host unit tests (`make xs-test`) |
| `SeriousPuck/nrf52840_s140_v7.ld` | linker script for the XIAO's bootloader (S140 7.3.0, app at 0x27000) |
| `tools/sp_uart.py` | UART sniffer for a 3.3 V USB-UART adapter |

Everything in the OpenPuck sources is behind `SERIOUSPUCK` (set by `make xs-nrf`); a normal
`make build` is unchanged.

## Build

Needs what `make build` needs (arduino-cli with the Adafruit nRF52 core, adafruit-nrfutil) plus
`cmake`, `arm-none-eabi-gcc` and [pico-sdk](https://github.com/raspberrypi/pico-sdk) 2.x
(`PICO_SDK_PATH`, default `../pico-sdk` next to this repository).

```sh
make xs          # build/xs/seriouspuck-nrf52840-xiao.uf2 + seriouspuck-rp2040-bridge.uf2
make xs-nrf XS_SD=6   # build/xs/seriouspuck-nrf52840-xiao-sd6.uf2, bootloader with S140 6.1.1
make xs-test     # host unit tests, no SDK needed
make xs XS_UART=d2d3   # both images with the UART on D2/D3 instead of D6/D7
```

Settings are edited in the WebUSB panel (Steam mode, **SeriousPuck XS** card) and stored on the nRF
in `/xs.bin`: `OpenPuck/xs_config.{h,cpp}`, field table `OpenPuck/src/seriouspuck/xs_settings.hpp`.
User guide: [`docs/XBOX_SERIES.md`](../docs/XBOX_SERIES.md).

## Parts

| Qty | Part |
| --- | --- |
| 1 | Seeed XIAO nRF52840 (plain, not Sense / Plus) |
| 1 | Seeed XIAO RP2040 |
| 4 | 2.54 mm header pins |
| 1 | USB-C OTG adapter (USB-C plug -> USB-A socket) for the RP2040 |
| - | original Xbox Series X|S or One controller + its USB cable |
| optional | powered USB hub, if the RP2040 cannot power the pad |
| recommended | multimeter |

## Wiring

XIAO pad order with USB-C at the top: left column D0..D6, right column 5V, GND, 3V3, D10..D7.
The boards are stacked, same orientation, nRF52840 on top, on four pins:

| nRF52840 (top) | RP2040 (bottom) | |
| --- | --- | --- |
| D6 (P1.11) = RX | D6 (GP0) = TX | UART 1 Mbaud, 3.3 V |
| D7 (P1.12) = TX | D7 (GP1) = RX | UART |
| GND | GND | |
| 5V | 5V | console 5 V on to the RP2040 and its USB host port |

If a D6 or D7 pad is damaged, build with `XS_UART=d2d3` and use D2 (P0.28 RX / GP28 TX) and D3 (P0.29
TX / GP29 RX) instead. Both boards need the same choice.

3V3 stays unconnected. Leave D9 and D10 free as well: the build uses the Feather pin map, which
drives those XIAO pads (D9 high, D10 = OpenPuck's status LED).

The nRF52840's USB-C goes to the console (or a PC); the RP2040's USB-C is the **host port** (OTG adapter). The 5 V on the host port comes from the console through the nRF's USB-C,
the 5V pins and the RP2040's VBUS. **Never plug USB into both boards at the same time**: the 5 V of the
two hosts would be joined.

## Flashing and first start

The panel's **Firmware** tab (Mapping, Xbox Series; `#flash`) writes both images from Chrome, Edge or Brave on a computer: the nRF52840
over the bootloader's serial port, the RP2040 over PICOBOOT. The board has to be in its bootloader (RST
twice, or B held while plugging in). On Linux the RP2040 needs a udev rule once:

```sh
echo 'SUBSYSTEM=="usb", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="0003", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/60-rp2040-boot.rules
sudo udevadm control --reload
sudo udevadm trigger --action=add --subsystem-match=usb --attr-match=idVendor=2e8a
```

Flashing and USB need no browser flags. Connecting over Bluetooth does in some browsers:

| Browser | Flag to enable |
| --- | --- |
| Brave, every system and Android | `brave://flags/#brave-web-bluetooth-api` |
| Brave, Chrome, Edge on Linux | `chrome://flags/#enable-experimental-web-platform-features` (`brave://`, `edge://`) |
| Chrome, Edge on Windows, macOS, Android | none |

`make xs-publish` builds the images the page offers. By hand:

1. **nRF52840**: plug it in alone, double-click RST, open `INFO_UF2.TXT` on the drive: S140 7.3.0
   (usual) -> `seriouspuck-nrf52840-xiao.uf2`, S140 6.1.1 -> the `-sd6` file. Copy it to the drive.
2. **RP2040**: nRF unplugged; hold B (BOOT), plug the RP2040's USB-C into the PC, release, copy
   `seriouspuck-rp2040-bridge.uf2`.
3. **Solder** the four pins (above). Check 5V-GND is not a short.
4. **VBUS check**: only the nRF plugged into a PC, OTG adapter in the RP2040, measure the adapter's
   USB-A VCC (pin 1) to GND (pin 4): about 5 V. Much less or none: use a powered hub on the RP2040.
5. **Pad test**: plug the pad into the adapter. RP2040 blue LED: blinking = pad found and starting,
   on = pad started (its Xbox button lights).
6. **Pair** the Steam Controller: with nothing paired the nRF starts in Steam mode; plug only the nRF
   into a PC with Steam and pair as with the original puck.
7. **Console**: pad (directly or through a powered hub) on the RP2040, nRF52840 USB-C into the
   console. Once logged in the pad can be unplugged until the console sleeps. The nRF's RGB LED:
   red blinking = no bridge, red = no started pad, blue = pad ready, green = console authenticated.

Modes: with a paired controller power-on starts in the Xbox mode. Back-4 + A gives Steam mode for one
boot (pairing, OpenPuck config panel); back-4 + X or a replug returns to the Xbox mode. If the console
starts auth before the pad is ready, the nRF drops off USB for 250 ms so the console starts over.

## Controls

The Steam Controller and the real pad are combined (buttons OR-ed, sticks added, triggers max).

**Steam Controller**: sticks, ABXY, bumpers, analog triggers, D-pad, stick clicks, Menu / View, Steam
= Xbox button, touching a trackpad moves that side's stick. Gyro aim on the right stick, by default
while LT is pressed (yaw, full stick at 360 deg/s, curve 70 %, dead-zone offset 20 %, smoothing
70 %). The mouse-like
trackpad is the trackpad mouse of the other modes with the camera for a cursor: same formula, same
**Sensitivity** (lower = faster) and **Glide / friction**, set per profile. Paddles are unbound by default. All of it is set in the panel.

Lay the controller still for a second after it connects: the gyro finds its zero point first.

## UART protocol

1 Mbaud 8-N-1. Each frame is COBS-encoded and ends with `00`. Decoded:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 | version (`1`) |
| 1 | 1 | type |
| 2 | 2 | sequence number (per direction; gaps are counted as lost) |
| 4 | 2 | payload size |
| 6 | N | payload |
| 6+N | 2 | CRC-16/CCITT-FALSE over header and payload |

Little endian throughout. Bad frames are dropped and counted (shown in the panel).

| Type | Name | Direction | Payload |
| ---: | --- | --- | --- |
| 16 | `GipToPad` | nRF -> RP2040 | 1..64 bytes, raw GIP packet for the pad (console auth, unchanged) |
| 17 | `GipFromPad` | RP2040 -> nRF | 1..64 bytes, raw GIP packet from the pad: auth answers and ACKs, input `0x20`, Guide `0x07` |
| 18 | `HostStatus` | RP2040 -> nRF | `flags:u8, vid:u16, pid:u16, link_revision:u8`; flags: 0 pad mounted, 1 pad started. On change, every second, after `Hello`. Bridges older than `link_revision` send the first 5 bytes (read as revision 0) |
| 21 | `Command` | nRF -> RP2040 | `u8`: 1 Hello, 2 reboot to USB bootloader, 3 restart the pad start-up |
| 22 | `BridgeBuild` | RP2040 -> nRF | `id:u32, time:u32`, the image's build stamp. After every `HostStatus`. |

Types 1..3 belonged to the earlier GP2040-CE prototype and 19..20 carried keyboard and mouse
reports up to link revision 1; all are rejected. `kLinkRevision` (`protocol.hpp`) is raised whenever the meaning of a frame changes; the panel compares the bridge's
value with the nRF's and names the board to update. The nRF sends `Hello` every second until it hears the bridge and treats it
as gone after 3 s of silence. The bridge starts the pad itself (descriptor request after 250 ms
without an announce, power on, LED, rumble on); auth then goes console -> nRF -> `GipToPad` -> pad ->
`GipFromPad` -> nRF -> console, and the pad produces both the answers and the ACKs. Console rumble
goes to the Steam Controller and, unless switched off in the panel, also to the pad (`GipToPad`).

`tools/sp_uart.py sniff PORT` prints the frames on one wire (adapter RX on nRF D7 or RP2040 D6, GND to
GND). `tools/sp_uart.py bridge PORT` talks to a bare RP2040 (adapter TX -> RP D7, RX <- RP D6) and asks for
its status every second.
