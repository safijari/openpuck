# Xbox Series mode (mode 14) — auth pad

An Xbox One / Series console accepts a wired controller only after it
authenticates. The keys for that are inside Microsoft's controllers, so
firmware can't answer on its own. Mode 14 borrows the answers from a **real
Xbox controller**, using the same raw relay as GP2040-CE's Xbox One mode:

- OpenPuck shows the console a wired Xbox One controller: `0E6F:02A4`, one
  vendor interface `FF/47/D0` (GIP).
- The console's auth packets (GIP command `0x06`) go to the real controller
  unchanged. Its answers and ACKs come back to the console unchanged.
- Input comes from the Steam Controller (with gyro aim), a USB keyboard and
  mouse, and the real controller, all combined.

The console authenticates once per USB connection: at power-on, after waking
from sleep, after a replug or mode switch, and after the puck resets. Between
those the real controller can be unplugged.

This mode is only in the **SeriousPuck XS** build (`make xs-nrf`). The plain
OpenPuck images don't have it.

## Why extra hardware

The nRF52840's single USB controller is a device, and it is already the
controller the console sees. The real Xbox controller is also a USB device and
needs a USB **host** to plug into. A Seeed XIAO RP2040 provides one (its native
USB in host mode, through an OTG adapter). It talks to the nRF over a 1 Mbaud
UART and also forwards a keyboard and mouse.

## Parts

- **Seeed XIAO nRF52840** (plain, not Sense / Plus) running the XS image.
- **Seeed XIAO RP2040** running the bridge image.
- A USB-C OTG adapter (USB-C plug → USB-A socket) for the RP2040.
- An original Xbox Series X|S or Xbox One controller and its USB cable.
- Optional: a USB hub for controller + keyboard + mouse. Use a powered hub if
  the controller doesn't start on an unpowered one.

## Wiring

The boards stack on four pins, same orientation, nRF52840 on top:

| nRF52840 | RP2040 | |
|---|---|---|
| D2 (P0.28) RX | D2 (GP28) TX | UART, 3.3 V |
| D3 (P0.29) TX | D3 (GP29) RX | UART |
| GND | GND | |
| 5V | 5V | console 5 V to the RP2040 and its host port |

3V3 stays unconnected, and so do D9 and D10: this build drives those pads (D9
high, D10 = OpenPuck's status LED). The nRF52840's USB-C goes to the console. The RP2040's
USB-C is the host port, so the OTG adapter goes there. **Never plug USB into
both boards at once**: that joins the 5 V of two hosts.

`SeriousPuck/README.md` has the full build, flashing and UART protocol
details.

## Bring-up

1. Flash both boards (`make xs`), solder the four pins and pair the Steam
   Controller in Steam mode. With nothing paired the puck always boots into
   Steam mode.
2. Plug the controller into the RP2040's OTG adapter. Check the RP2040's blue
   LED: blinking means the controller was found and is starting, solid means
   it is started (its Xbox button lights up).
3. In Steam mode, open the WebUSB panel and select **Xbox Series (auth pad)**.
   Like the other console modes, the panel can't reach the puck in mode 14.
   Back-4 + A returns to Steam mode for one boot. With a paired controller the
   puck boots into mode 14 by itself.
4. The XIAO nRF52840's RGB LED shows the mode-14 state:

   | LED | Meaning |
   |---|---|
   | red, blinking | no answer from the RP2040 (wiring, power, bridge image) |
   | red | bridge up, no started Xbox controller on it |
   | blue | controller ready, console hasn't finished auth yet |
   | green | console authenticated |

5. Bench check without a console: plug the nRF52840 into a PC. Linux binds
   `xpad` to `0e6f:02a4` and the puck appears in `evtest` / `jstest`. Windows
   loads its own Xbox driver through the `XGIP10` OS descriptor. Without a
   console nobody starts auth, so the LED stays blue. That is expected.
6. Plug into the console. If the console starts auth before the controller is
   ready, the puck drops off USB for 250 ms so the console starts over.

## Settings (WebUSB panel)

In Steam mode the panel shows a **SeriousPuck XS** card when the XS image is
running. The settings are saved on the puck (`/xs.bin`) one second after the
last change. Mode 14 applies them as soon as it starts.

- **Gyro → right stick**: when active (off, always, while touching the right
  trackpad, while LT is held), horizontal axis (yaw or roll), sensitivity,
  curve, dead-zone offset, smoothing, axis inversion.
- **Mouse → right stick**: sensitivity, curve, dead-zone offset, smoothing.
- **Steam Controller**: trackpads as sticks, the four back paddles (any Xbox
  button), and console rumble on the Xbox controller as well.
- **Keyboard**: one key per Xbox button, left-stick direction, trigger and the
  menu-mode toggle. Modifiers (Shift, Ctrl, Alt) can be bound too.
- **Mouse buttons**: five buttons in normal mode, left and right in menu mode.
- **Restore defaults**.

The card also shows the bridge state:

- whether the RP2040 answers;
- the Xbox controller's VID:PID and whether it is started;
- keyboard and mouse presence;
- UART bad / lost frames.

**Restart controller** re-runs the controller start-up. **RP2040 →
bootloader** reboots the bridge into its `RPI-RP2` drive for a firmware update.
Unplug the nRF52840 and plug the RP2040's USB-C into the PC first, because the
two USB ports must not be powered at the same time.

## WebUSB protocol additions

XS firmware appends a capability byte `0x58` at blob offset 197 (JS `p[195]`).
The panel sends the commands below only after it sees that byte, so a non-XS
puck is never sent an opcode it doesn't parse.

| Op | Bytes | Meaning |
|---|---|---|
| `0x26` | `[op][field][value]` | set one setting (`field` `0xFF` restores all defaults) |
| `0x27` | `[op]` | read the settings |
| `0x28` | `[op][cmd]` | bridge command: 1 status now, 2 RP2040 bootloader, 3 restart controller |

Each one is answered by `[0xAE][len]` followed by:

- `[version][count][count setting bytes]`;
- `[bridgeAlive][hostFlags][padVid u16][padPid u16][badFrames u32]`;
- `[rxBytes u32][uartErrors u32][errorSrc][decoderBad u32][lost u32][ringOverruns u32]`
  (`errorSrc` ORs the UARTE ERRORSRC bits: 1 overrun, 2 parity, 4 framing, 8 break);
- `[pinProbe][bridgeLinkRevision][nrfLinkRevision]`: the RX-wire test result (`SP_PROBE_*`) and
  `kLinkRevision` as reported by the bridge (0 = bridge too old to report it) and as built into
  the nRF. The panel asks for an update of the older side when they differ;
- `[appBase >> 12]`: `0x27` on an S140 7.x bootloader, `0x26` on S140 6.x. The panel's firmware
  update accepts only images linked for that base.

The field numbers are `XsField` in `OpenPuck/src/seriouspuck/xs_settings.hpp`.

Opcodes `0x26..0x28` and the `0xAE` frame exist only in the SeriousPuck XS build. Upstream
OpenPuck could assign the same numbers to something else, so they would need agreeing on before
this mode is proposed upstream.

## Status / limits

- Builds, host unit tests pass. The auth relay and the keyboard/mouse mapping
  were tested on an Xbox Series with a GP2040-CE prototype. This OpenPuck
  integration has not yet been tested on a console.
- Only controllers with the Xbox One interface (`FF/47/D0`) are picked up.
  Xbox 360 controllers and third-party pads without Microsoft's auth chip
  can't authenticate.
- Keyboard and mouse must speak the HID boot protocol. Most do. Some gaming
  mice expose extra buttons only in report protocol.
