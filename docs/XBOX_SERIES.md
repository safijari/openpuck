# Xbox Series X|S mode (mode 15)

Presents the Steam Controller as a wired Xbox Series X|S controller (`045E:0B12`) speaking MS-GIPUSB, the
Gaming Input Protocol over USB. **PC only**: an Xbox console authenticates the controller's security chip, which
the puck does not have.

Tested on Windows 11: the Xbox Accessories app and Steam recognize it as an Xbox Series X controller, and rumble and
the impulse triggers were tuned on hardware in Forza Horizon 5.

What it adds over the Xbox 360 mode: a Share button (map a back paddle or QAM to "Share (Series X|S)" on the
panel's Mapping page) and impulse triggers. The Steam Controller has no trigger motors, so each one plays as a
tone on the trackpad of its side, while the two main motors play on the grips. One controller at a time; the first
bonded one that is on is used.

The game sends only a strength per trigger, so the puck picks the sound of the tone (`gip_pad_tone.h`): pitch
160-175 Hz below half strength and 200-220 Hz above it, a 20-40 Hz LFO for the roughness of a motor, +9 dB at full
strength. The range was tuned by feel on hardware. The gap is deliberate: the trackpads ring at 135 and 185-190 Hz.

## Getting in and out

Select **Xbox Series X|S** on the panel's Modes page, or assign it to a back-4 chord. The mode has no WebUSB, so
the panel disconnects. Hold all four back buttons and press **A** to return to Steam mode; this works while the
PC sleeps or has refused the device, too.

## USB: one device, the genuine descriptors

The mode serves the genuine wired controller's descriptors byte for byte (`gip_usb_desc.h`): USB 2.00, class
`FF/47/D0`, three interfaces (GIP data, headset audio, bulk), the MS OS 1.0 compatible ID `XGIP10` and no BOS. The
one difference is the audio endpoint number, because the nRF52840 has isochronous only on EP8. Audio is not
routed: the endpoints are there because the genuine controller has them.

> **Do not add an interface to this mode.** With WebUSB or the wake mouse next to it the device becomes a
> composite one. Windows' `usbccgp` then splits the GIP interface off, and `dc1-controller` starting on that child
> device **blue-screens Windows** (0x7E in `Wdf01000`) every time the puck enumerates.

A puck may have USB as its only way in, so three things guard against that state:

- **Attach guard** (`xboxSeriesCheckBeforeAttach`): right before attaching, the live descriptors are compared with
  the expected bytes. On any difference the puck saves Steam mode and reboots without the host having seen it.
- **Boot guard** (`gip_guard.h`): with "Persist last mode" on, each boot into this mode counts until the host's
  driver has started the controller and kept it up for 5 s. The third unconfirmed boot in a row runs Steam mode.
- **Enumeration guard**: a PC that crashes and reboots enumerates the puck again without resetting it. After five
  enumerations without a running driver the puck goes back to Steam mode by itself.

With "Persist last mode" off, a replug lands in Steam mode anyway.

## Protocol

`gip_proto.h` holds the protocol without any Arduino dependency:

- Hello (firmware 5.9.2709) every 500 ms, chunked metadata, status, input `0x20` (44 bytes), Guide `0x07`, clock
  probe `0x0D`, extended commands `0x1E`, four-motor rumble `0x09` with duration, delay and repeat.
- The device ID and the serial are hashes of the board's own hardware ID. The device ID keeps the `7E ED 8x`
  prefix of genuine controllers; without it the Xbox Accessories app reports "update required".
- **Security (`0x06`)**: MS-GIPUSB 5.1 lets a USB controller opt out of authentication on PCs (Windows 10 21H2 and
  later) by listing `{7A34CE77-7DE2-45C6-8CA4-0042C08BD94A}` in its metadata. The puck does, and declines the
  exchange cleanly if a host starts it anyway.

## Validation

```sh
python3 tools/test-gip.py
```

needs Python 3 and a C++17 compiler (`CXX`). It replays a genuine controller's start-up exchange, and checks the
descriptors, both guards, security, rumble, the trigger tones, power states and malformed input. It does not run the USB
class driver in `mode_xbox_series.cpp`.

Hardware checklist for a change to this mode's USB side. Keep "Persist last mode" **off** for the first run and save
your work on the PC:

1. Switch to the mode on Windows 11: no blue screen, and Device Manager shows one "Xbox Gaming Device" / "Xbox
   Controller" without a warning sign.
2. Every button, both triggers and both sticks in the Xbox Accessories app or a gamepad tester; Guide; a paddle
   mapped to Share.
3. Rumble in a game, including one longer than three seconds, and that it stops when the game does. Impulse triggers
   on the trackpad of their side, the main motors on the grips.
4. Back-4 + A returns to Steam mode, also while the PC sleeps.
5. Sleep and wake, a PC reboot with the puck plugged in, and a replug with "Persist last mode" on.
6. Steam open and closed; Linux (`xpad`).
