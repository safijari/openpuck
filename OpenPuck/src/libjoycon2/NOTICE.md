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
wake (`jc2_wake.cpp`, items 1-2), for the BLE config console
(`ble_console.cpp`, item 3), and for the central role that Xbox-controller-
over-BLE input needs (`xbox_link`, item 4). Re-apply these after any
`sync-libjoycon2.sh` run, and consider upstreaming them -- they are generic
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
3. `jc2_ll.h`, `jc2_ll_core.h/.c`, `jc2_ll_nrf52.c`, `jc2_ll_loopback.c` --
   run the Link Layer under a host profile other than the Joy-Con 2 GATT
   server. All of it is inert until `jc2_ll_set_profile()` /
   `jc2_ll_set_adv_params()` are called, so Joy-Con 2 mode is unchanged:
   - `jc2_ll_set_profile()`: hand every reassembled L2CAP frame (any CID) to an
     integrator callback instead of `jc2_att.c`, and optionally replace the
     LL_FEATURE_RSP mask.
   - `jc2_ll_send_l2cap()` (and the `jc2_ll_enqueue_l2cap()` it wraps, which
     `jc2_ll_enqueue_l2cap_att()` now forwards to): transmit on any CID.
   - `jc2_ll_set_adv_params()`: random-address advertising (TxAdd in ADV_IND /
     SCAN_RSP, RxAdd match on SCAN_REQ / CONNECT_IND) and a configurable
     advertising interval in place of the fixed 18.5 ms.
   - `jc2_ll_drop()`: abandon a link locally without LL_TERMINATE_IND.
4. `jc2_ll.h`, `jc2_ll_core.h/.c`, `jc2_ll_nrf52.c`, `jc2_ll_loopback.h/.c` --
   the central (master) role, and more than one host on the Link Layer, for
   Xbox controllers over BLE (docs/XBOXBT.md). Nothing here runs until a scan or
   a connection is requested, so the peripheral paths behave as before.
   - `JC2_MAX_LINKS` is 4: links 0-1 stay with the peripheral host (Joy-Con 2 or
     the BLE console), links 2-3 are the pads. `jc2_ll_set_link_profile()` gives
     a link callbacks of its own; `jc2_ll_init(NULL)` keeps the existing ones.
   - `jc2_ll_scan_start()/stop()/pop()`: duty-cycled scanner on channels
     37/38/39. Adverts go to a loop-context ring.
   - `jc2_ll_connect_arm()` + `jc2_ll_set_connect_filter()`: the CONNECT_IND is
     sent from the radio ISR, T_IFS (150 us) after the advert it answers. The
     advertiser listens at that moment only, so it cannot be sent from loop().
     It carries the connection's access address and CRC seed in its payload but
     goes out with the advertising ones.
   - Master connection events are transmit-first and timed by hardware: TIMER0
     CC0 starts the radio through the pre-programmed PPI channel 20, so interrupt
     latency does not move the anchor. `jc2_ll_master_tx()` / `_rx()` (core) hold
     the acknowledgement logic. The radio transmits from a copy, so a CPU stall
     (flash erase) can not corrupt the PDU that may have to be sent again.
   - The event scheduler serves any mix of links: master anchors are placed
     `JC2_MASTER_SPACING_US` apart, and the radio gaps the ESB code runs in are
     computed over all links.
   - `jc2_ll_start_enc()`: initiator side of the encryption procedure.
   - The loopback backend can play the peer of a master link
     (`jc2_lb_hear_adv()`, `jc2_lb_master_tx()/_rx()`, `jc2_lb_link_loss()`);
     tests/xboxbt drives it with simulated controllers.

Everything else is upstream v0.1.0 unmodified.
