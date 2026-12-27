# Vendored libjoycon2

Upstream: https://github.com/bmmund/libjoycon2

Pinned release: **v0.1.0**
Pinned git revision: **aef70cb3a4ff42c65b887a62afebdc56895eeea9**

Vendored unmodified into OpenPuck on **2026-11-22** via `tools/sync-libjoycon2.sh`.
Only `src/*.c`, `src/*.h`, and [LICENSE](LICENSE) are vendored; upstream tests,
examples, and protocol docs live in the upstream repository.

## Licensing and attribution

libjoycon2 is licensed under the **MIT License**. See [LICENSE](LICENSE).

- Copyright (c) 2026 Braden Mund

Protocol notes and Switch 2 Joy-Con 2 BLE / GATT / report documentation live in
[https://github.com/bmmund/libjoycon2/blob/v0.1.0/docs/protocol-map.md](https://github.com/bmmund/libjoycon2/blob/v0.1.0/docs/protocol-map.md).

## Integration contract

- OpenPuck instantiates a single static `jc2_device_t` and injects LittleFS
  bond persistence (`/jc2_bonds.bin`) via `jc2_callbacks_t`.
- `jc2_ll_nrf52.c` owns `RADIO_IRQHandler`, `TIMER0_IRQHandler`, and
  `SWI0_EGU0_IRQHandler` while Joy-Con 2 BLE mode is active and exposes
  `jc2_ll_acquire_gap()` / `jc2_ll_remaining_gap_us()` / `jc2_ll_release_gap()`
  for 2.4 GHz Steam Controller ESB coexistence.
- To update to a newer upstream release, run:
  `./tools/sync-libjoycon2.sh https://github.com/bmmund/libjoycon2.git <tag>`

## OpenPuck delta (local patches on top of v0.1.0)

The vendored copy carries small local patches for the Switch-mode BLE console
wake (`jc2_wake.cpp`). Re-apply these after any `sync-libjoycon2.sh` run, and
consider upstreaming them -- they are generic "wake a sleeping console"
primitives, not OpenPuck-specific:

1. `jc2_proto.h/.c` -- `jc2_proto_adv_set_wake()`: sets/clears the Switch 2
   wake-request byte (0x81) at adv31[16] (payload[9] of the Nintendo 0x0553
   manufacturer data), as captured off real hardware (see pair-raught's
   `build_adv_data`).
2. `joycon2.h/.c` -- `jc2_device_t.wake_pending` / `.halted`,
   `jc2_request_wake()`, and `jc2_halt()`: arm the wake byte in every
   (re)started advert, and freeze the advert/reconnect FSM after an excursion
   so `jc2_poll()` only drains LL events and flushes a dirty bond instead of
   advertising forever and holding the radio. `jc2_request_wake(..., false)`
   rebuilds a live advert too, so a disarmed wake byte does not linger.

Everything else is upstream v0.1.0 unmodified.
