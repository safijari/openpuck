# Xbox Series mode (mode 15) — auth pad

An Xbox One / Series console accepts a wired controller only after it
authenticates. The keys for that are inside Microsoft's controllers, so
firmware can't answer on its own. Mode 15 borrows the answers from a **real
Xbox controller**, using the same raw relay as GP2040-CE's Xbox One mode:

- OpenPuck shows the console a wired Xbox One controller: `0E6F:02A4`, one
  vendor interface `FF/47/D0` (GIP).
- The console's auth packets (GIP command `0x06`) go to the real controller
  unchanged. Its answers and ACKs come back to the console unchanged.
- Input comes from the Steam Controller (with gyro aim) and the real
  controller, combined.

The console authenticates once per USB connection: at power-on, after waking
from sleep, after a replug or mode switch, and after the puck resets. Between
those the real controller can be unplugged.

The real controller keeps its power through a mode switch or a console restart,
and does not answer a second session until it is reset. The puck therefore
resets it whenever the console opens a new one. It also reconnects USB by itself
when the console comes back from standby without enumerating it again, and when
authentication stalls for 15 s (at most three times in a row).

This mode is only in the **SeriousPuck XS** build (`make xs-nrf`). The plain
OpenPuck images don't have it.

## Why extra hardware

The nRF52840's single USB controller is a device, and it is already the
controller the console sees. The real Xbox controller is also a USB device and
needs a USB **host** to plug into. A Seeed XIAO RP2040 provides one (its native
USB in host mode, through an OTG adapter). It talks to the nRF over a 1 Mbaud
UART.

## Parts

- **Seeed XIAO nRF52840** (plain, not Sense / Plus) running the XS image.
- **Seeed XIAO RP2040** running the bridge image.
- A USB-C OTG adapter (USB-C plug → USB-A socket) for the RP2040.
- An original Xbox Series X|S or Xbox One controller and its USB cable.
- Optional: a powered USB hub, if the controller doesn't start on the
  RP2040's port alone.

## Wiring

The boards stack on four pins, same orientation, nRF52840 on top:

| nRF52840 | RP2040 | |
|---|---|---|
| D6 (P1.11) RX | D6 (GP0) TX | UART, 3.3 V |
| D7 (P1.12) TX | D7 (GP1) RX | UART |
| GND | GND | |
| 5V | 5V | console 5 V to the RP2040 and its host port |

D2/D3 are the backup pair (same directions: D2 nRF RX, D3 nRF TX): build both
images with `make xs XS_UART=d2d3`.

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
   In mode 15 the panel reaches the puck only over Bluetooth.
   Back-4 + A returns to Steam mode for one boot. With a paired controller the
   puck boots into mode 15 by itself.
4. The XIAO nRF52840's RGB LED shows the mode-15 state:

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

## Console power

- When the console goes to sleep, the Steam Controller is switched off: about 4 s
  after the console suspends the USB port, or at once if it sends the GIP power-off
  command.
- Switching the Steam Controller on starts the console, from 3 s after the
  console switched it off. If it is still on, or was told to stay on through standby
  (serial console option), hold Steam for about a second instead. Both use USB
  remote wakeup.

## Settings (WebUSB panel)

In Steam mode, over USB, the **Mapping** page has an **Xbox Series** tab when the XS
image is running (the previous panel, `legacy.html`, shows a **SeriousPuck XS**
card instead). The settings are saved on the puck (`/xs.bin`, `/xs2.bin` to `/xs4.bin`) one second after the
last change. Mode 15 applies them as soon as it starts.
New defaults in an update do not touch settings already saved.

The tab also works over Bluetooth, so the settings can be tuned while the puck
is plugged into the console: turn on **Bluetooth access** on the Overview page
once over USB, then use the panel's Bluetooth button. A change applies at once.

The bridge commands (restart controller, wire test, RP2040 bootloader) stay
USB-only, because the Bluetooth link has no authentication.

- **Gyro → right stick**: when active (off by default, always, while touching
  the right trackpad, while LT is held, while a grip or both are held),
  horizontal axis (yaw or roll), sensitivity, curve, dead-zone offset, smoothing, axis inversion.
- **Back paddles and QAM**: any Xbox button, including Share, LT and RT. QAM is
  **Default (per-mode)** at first, which is Share here. A paddle set to LT also counts as LT for the gyro.
- **Behaviour**: A/B + X/Y swap (face buttons only, remapped buttons keep their
  target), trackpad haptics, rumble on the Steam Controller and on the Xbox
  controller (off by default), LED brightness. The Steam Controller has no motors in
  its triggers: the console's trigger rumble plays on the trackpad of the same side.
- **Trackpad → stick**: each trackpad off (default), left stick or right stick;
  the left one can also be the D-pad (touch), four-way or eight-way.
- **Mouse-like** for the right trackpad: the trackpad mouse of the other modes
  with the camera for a cursor. **Sensitivity** (lower = faster) and **Glide /
  friction** mean the same as in Feel, but are set per profile; the dead-zone
  offset crosses the game's stick dead zone. A real USB mouse next to the controller is not offered: the
  console authenticated the controller but never polled the mouse interface,
  with device class 0xFF, 0x00 and 0xEF alike.
- **Trackpad clicks**: any Xbox button for each trackpad, or the left one as four
  buttons (up, right, down, left).
- **Gyro button**: a paddle, QAM or a trackpad click that turns the gyro on while
  held, pauses it while held, or toggles it. It no longer sends its own mapping.
- **Sticks and triggers**: dead zone and curve per stick; start and full point per
  trigger, for a hair trigger.
- **Battery**: the console shows every wired controller as plugged in, an original
  one with batteries included, so the panel offers no option for it. The panel
  itself shows the Steam Controller's level.
- **Profiles**: four independent sets of all the settings above. Hold QAM and press
  D-pad up, right, down or left for profile 1 to 4; the controller ticks the
  number. While this is on, a short QAM press is sent on release and a long one
  after 0.4 s.
- **Restore defaults** (of the profile in use).

The card also shows the bridge state:

- whether the RP2040 answers;
- the Xbox controller's VID:PID and whether it is started;
- UART bad / lost frames.

**Restart controller** re-runs the controller start-up. **RP2040 →
bootloader** reboots the bridge into its `RPI-RP2` drive for a firmware update.
Unplug the nRF52840 and plug the RP2040's USB-C into the PC first, because the
two USB ports must not be powered at the same time.

## WebUSB protocol additions

XS firmware appends a capability byte `0x58` at blob offset 202 (panel payload `p[200]`).
The panel sends the commands below only after it sees that byte, so a non-XS
puck is never sent an opcode it doesn't parse.

| Op | Bytes | Meaning |
|---|---|---|
| `0x26` | `[op][field][value]` | set one setting (`field` `0xFF` restores all defaults, `0xFE` switches to profile `value`, `0xFD` copies the profile in use over profile `value`) |
| `0x27` | `[op]` | read the settings |
| `0x28` | `[op][cmd]` | bridge command: 1 status now, 2 RP2040 bootloader, 3 restart controller |
| `0x29` | `[op][since u16]` | read the event log from entry `since` on, over Bluetooth only |

`0x29` is answered by `[0xAF][len][next u16][first u16][now ms u32]`, then
`[ms u32][event][arg]` per entry (`OpenPuck/xs_log.h`). The others are answered by `[0xAE][len]` followed by:

- `[version][count][count setting bytes]`;
- `[bridgeAlive][hostFlags][padVid u16][padPid u16][badFrames u32]`;
- `[rxBytes u32][uartErrors u32][errorSrc][decoderBad u32][lost u32][ringOverruns u32]`
  (`errorSrc` ORs the UARTE ERRORSRC bits: 1 overrun, 2 parity, 4 framing, 8 break);
- `[pinProbe][bridgeLinkRevision][nrfLinkRevision]`: the RX-wire test result (`SP_PROBE_*`) and
  `kLinkRevision` as reported by the bridge (0 = bridge too old to report it) and as built into
  the nRF. The panel asks for an update of the older side when they differ;
- `[appBase >> 12]`: `0x27` on an S140 7.x bootloader, `0x26` on S140 6.x. The panel's firmware
  update accepts only images linked for that base;
- `[gx gy gz s16][imuTimestamp u32][gate]`: the active controller's raw gyro and the gyro gate
  (bit 0 right pad touched, bit 1 LT held, bit 2 left grip, bit 3 right grip, bit 4 gyro button). The panel's gyro tester replays the
  mode-15 mapper on it.

The field numbers are `XsField` in `OpenPuck/src/seriouspuck/xs_settings.hpp`.

Opcodes `0x26..0x29` and the `0xAE` / `0xAF` frames exist only in the SeriousPuck XS build. Upstream
OpenPuck could assign the same numbers to something else, so they would need agreeing on before
this mode is proposed upstream.

## Status / limits

- Tested on an Xbox Series console: authentication, input, the Guide button,
  switching the console off, and starting it with the Steam Controller.
- Not tested: Xbox One consoles, S140 6.x bootloaders.
- Only controllers with the Xbox One interface (`FF/47/D0`) are picked up.
  Xbox 360 controllers and third-party pads without Microsoft's auth chip
  can't authenticate.
