# Xbox controller host tests

```sh
python3 tools/test-xboxbt.py
```

Needs a C and a C++17 compiler only. The runner builds the production sources with
UndefinedBehaviorSanitizer and `-Werror`.

| Suite | Covers |
|---|---|
| `test_xbox_hid` | report decode, rumble encode, the synthesized `0x45` report |
| `test_xbox_smp` | pairing crypto against the Core Specification's sample data, refusals |
| `test_usb_order` | player order of the mounted USB interfaces |
| `test_xbox_link` | everything together: pairing, reconnect, order, errors, packet loss |

`sim_pad.h` is the simulated controller behind `test_xbox_link`. It is written from the
specification and does not share protocol code with the firmware, apart from the
AES/CCM and `c1`/`s1` functions that have published test vectors. The nRF52 radio
backend is not covered: timing needs hardware (docs/XBOXBT.md §7).
